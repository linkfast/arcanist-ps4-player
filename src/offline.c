#include "sync.h"
#include "offline.h"

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../third_party/cjson/cJSON.h"
#include "arcanist.h"
#include "autotest.h"
#include "player.h"
#include "strings.h"

#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif

#include "log.h"
#include "net.h"

#define DIR APP_DIR "/offline"
#define ART_DIR DIR "/art"
#define INDEX DIR "/index.json"
// Downloads stop when the card has less room than this.
#define KEEP_FREE (200ll * 1024 * 1024)
static const int ART_SIZES[] = { 64, 128, 256 };

typedef struct {
    cat_track_t t;
    int flac;          // the file decodes as FLAC (else MP3)
    long long bytes;
} saved_t;

typedef struct {
    char kind[12];
    char id[40];
    char title[128];
    char sub[160];
    char art[40];
    char (*ids)[40];
    int n;
    int failed;
} coll_t;

// What waits to download: a song (or a cover: art set, track id empty).
typedef struct {
    cat_track_t t;
    char art[40];
    char coll[40];
    int tries;
} job_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static saved_t *saved;
static int nsaved, saved_cap;
static coll_t *colls;
static int ncolls, colls_cap;
static job_t *queue;
static int nqueue, queue_cap;
static unsigned version;
static char current[128];
static int card_full;

// ── The index (under `lock`).

static int find_saved(const char *id)
{
    for (int i = 0; i < nsaved; i++)
        if (!strcmp(saved[i].t.id, id))
            return i;
    return -1;
}

static int find_coll(const char *id)
{
    for (int i = 0; i < ncolls; i++)
        if (!strcmp(colls[i].id, id))
            return i;
    return -1;
}

static void file_of(const char *id, int flac, char *out, size_t size)
{
    snprintf(out, size, DIR "/%s.%s", id, flac ? "flac" : "mp3");
}

static void art_file_of(const char *id, int size, char *out, size_t n)
{
    snprintf(out, n, ART_DIR "/%s-%d.jpg", id, size);
}

static int exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static void add_str(cJSON *o, const char *k, const char *v)
{
    cJSON_AddStringToObject(o, k, v ? v : "");
}

static const char *str(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static double num(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static void save_index(void)
{
    cJSON *root = cJSON_CreateObject(), *tracks = cJSON_AddArrayToObject(root, "tracks");
    for (int i = 0; i < nsaved; i++) {
        const cat_track_t *t = &saved[i].t;
        cJSON *o = cJSON_CreateObject();
        add_str(o, "id", t->id);
        add_str(o, "title", t->title);
        add_str(o, "artist", t->artist);
        add_str(o, "album", t->album);
        add_str(o, "albumId", t->album_id);
        add_str(o, "art", t->art);
        add_str(o, "format", t->format);
        cJSON_AddNumberToObject(o, "durationMs", t->duration_ms);
        cJSON_AddNumberToObject(o, "number", t->number);
        cJSON_AddNumberToObject(o, "disc", t->disc);
        cJSON_AddNumberToObject(o, "sampleRate", t->sample_rate);
        cJSON_AddNumberToObject(o, "size", (double)t->size);
        cJSON_AddBoolToObject(o, "flac", saved[i].flac);
        cJSON_AddNumberToObject(o, "bytes", (double)saved[i].bytes);
        cJSON_AddItemToArray(tracks, o);
    }
    cJSON *cs = cJSON_AddArrayToObject(root, "collections");
    for (int i = 0; i < ncolls; i++) {
        const coll_t *c = &colls[i];
        cJSON *o = cJSON_CreateObject();
        add_str(o, "kind", c->kind);
        add_str(o, "id", c->id);
        add_str(o, "title", c->title);
        add_str(o, "sub", c->sub);
        add_str(o, "art", c->art);
        cJSON *ids = cJSON_AddArrayToObject(o, "tracks");
        for (int k = 0; k < c->n; k++)
            cJSON_AddItemToArray(ids, cJSON_CreateString(c->ids[k]));
        cJSON_AddItemToArray(cs, o);
    }
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text)
        return;
    // Written aside, then put in place: a crash mid-write never leaves half an index.
    remove(INDEX ".new");
    FILE *f = fopen(INDEX ".new", "wb");
    int ok = f && fputs(text, f) >= 0;
    if (f)
        ok = fclose(f) == 0 && ok;
    free(text);
    if (ok) {
        remove(INDEX);
        rename(INDEX ".new", INDEX);
    }
}

static void load_index(void)
{
    FILE *f = fopen(INDEX, "rb");
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = n > 0 ? malloc((size_t)n + 1) : NULL;
    if (text) {
        text[fread(text, 1, (size_t)n, f)] = 0;
    }
    fclose(f);
    cJSON *root = text ? cJSON_Parse(text) : NULL;
    free(text);
    if (!root)
        return;
    const cJSON *o;
    cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(root, "tracks"))
    {
        saved_t s;
        memset(&s, 0, sizeof s);
        snprintf(s.t.id, sizeof s.t.id, "%s", str(o, "id"));
        snprintf(s.t.title, sizeof s.t.title, "%s", str(o, "title"));
        snprintf(s.t.artist, sizeof s.t.artist, "%s", str(o, "artist"));
        snprintf(s.t.album, sizeof s.t.album, "%s", str(o, "album"));
        snprintf(s.t.album_id, sizeof s.t.album_id, "%s", str(o, "albumId"));
        snprintf(s.t.art, sizeof s.t.art, "%s", str(o, "art"));
        snprintf(s.t.format, sizeof s.t.format, "%s", str(o, "format"));
        s.t.duration_ms = (int)num(o, "durationMs");
        s.t.number = (int)num(o, "number");
        s.t.disc = (int)num(o, "disc");
        s.t.sample_rate = (int)num(o, "sampleRate");
        s.t.size = (long long)num(o, "size");
        s.flac = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "flac"));
        s.bytes = (long long)num(o, "bytes");
        char path[160];
        file_of(s.t.id, s.flac, path, sizeof path);
        // The index says it; the card must agree.
        if (!s.t.id[0] || !exists(path))
            continue;
        if (nsaved == saved_cap) {
            saved_cap = saved_cap ? saved_cap * 2 : 64;
            saved = realloc(saved, (size_t)saved_cap * sizeof *saved);
        }
        saved[nsaved++] = s;
    }
    cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(root, "collections"))
    {
        coll_t c;
        memset(&c, 0, sizeof c);
        snprintf(c.kind, sizeof c.kind, "%s", str(o, "kind"));
        snprintf(c.id, sizeof c.id, "%s", str(o, "id"));
        snprintf(c.title, sizeof c.title, "%s", str(o, "title"));
        snprintf(c.sub, sizeof c.sub, "%s", str(o, "sub"));
        snprintf(c.art, sizeof c.art, "%s", str(o, "art"));
        const cJSON *ids = cJSON_GetObjectItemCaseSensitive(o, "tracks"), *id;
        int n = cJSON_GetArraySize(ids);
        c.ids = n ? calloc((size_t)n, sizeof *c.ids) : NULL;
        cJSON_ArrayForEach(id, ids)
        {
            if (cJSON_IsString(id) && c.ids)
                snprintf(c.ids[c.n++], 40, "%s", id->valuestring);
        }
        if (ncolls == colls_cap) {
            colls_cap = colls_cap ? colls_cap * 2 : 16;
            colls = realloc(colls, (size_t)colls_cap * sizeof *colls);
        }
        colls[ncolls++] = c;
    }
    cJSON_Delete(root);
}

// ── Downloading.

typedef struct {
    FILE *f;
    long long bytes;
    int stop;
} sink_t;

static size_t sink_data(const void *p, size_t n, void *user)
{
    sink_t *s = user;
    if (s->stop)
        return 0;
    size_t k = fwrite(p, 1, n, s->f);
    s->bytes += (long long)k;
    return k;
}

static int sink_stopped(void *user) { return ((sink_t *)user)->stop || app_quitting; }

// GETs `url` into `path` (written aside, then renamed). The HTTP status in *status; bytes in *bytes.
static int fetch(const char *url, const char *path, long *status, long long *bytes)
{
    char part[200];
    snprintf(part, sizeof part, "%s.part", path);
    remove(part);
    FILE *f = fopen(part, "wb");
    if (!f)
        return 0;
    static char buf[128 * 1024];
    setvbuf(f, buf, _IOFBF, sizeof buf);
    sink_t s = { f, 0, 0 };
    char err[160] = "";
    net_sink_t sink = {NULL, sink_data, sink_stopped, &s};
    int fetched = net_fetch("GET", url, NULL, NULL, 0, 30, &sink, status, err, sizeof err);
    if (fetched && (*status < 200 || *status >= 300))
        fetched = 0;
    int ok = fclose(f) == 0 && fetched && s.bytes > 0;
    if (!ok) {
        remove(part);
        return 0;
    }
    remove(path);
    rename(part, path);
    *bytes = s.bytes;
    return 1;
}

static long long card_free(void)
{
    struct statvfs v;
    if (statvfs(APP_DIR, &v) != 0)
        return -1;
    return (long long)v.f_bavail * (long long)v.f_frsize;
}

static void *worker(void *unused)
{
    (void)unused;
    app_thread_enter();
    for (;;) {
        pthread_mutex_lock(&lock);
        while (!nqueue || card_full) {
            if (app_quitting) {
                pthread_mutex_unlock(&lock);
                app_thread_leave();
                return NULL;
            }
            cond_wait_ms(&wake, &lock, 50);
        }
        job_t j = queue[0];
        int is_art = j.art[0] && !j.t.id[0];
        snprintf(current, sizeof current, "%s", is_art ? "" : j.t.title);
        version++;
        pthread_mutex_unlock(&lock);

        int done = 0, gone = 0;
        if (is_art) {
            for (size_t k = 0; k < sizeof ART_SIZES / sizeof ART_SIZES[0]; k++) {
                char path[160], rel[120], url[400];
                art_file_of(j.art, ART_SIZES[k], path, sizeof path);
                if (exists(path))
                    continue;
                snprintf(rel, sizeof rel, "/rest/v1/artwork/%s?size=%d", j.art, ART_SIZES[k]);
                arc_url(rel, url, sizeof url);
                long status;
                long long bytes;
                fetch(url, path, &status, &bytes);
            }
            done = 1;
        } else if (offline_has(j.t.id)) {
            done = 1;
        } else {
            long long room = card_free();
            if (room >= 0 && room < KEEP_FREE + j.t.size) {
                pthread_mutex_lock(&lock);
                app_log("offline: no room: %lld bytes free", room);
                card_full = 1;
                version++;
                pthread_mutex_unlock(&lock);
                continue;
            }
            int flac = player_plays_as_is(&j.t) && !strcmp(j.t.format, "FLAC");
            int converted = !player_plays_as_is(&j.t);
            char url[700], path[160];
            player_server_url(&j.t, converted, 0, url, sizeof url);
            file_of(j.t.id, flac, path, sizeof path);
            long status = 0;
            long long bytes = 0;
            app_log("offline: downloading %s", j.t.title);
            autotest_trace("offline: downloading %s (%s)", j.t.title, converted ? "converted" : j.t.format);
            done = fetch(url, path, &status, &bytes);
            if (!done && status >= 400 && status < 500) {
                // The signed link expired: the track read again.
                cat_track_t fresh;
                if (cat_track_fetch(j.t.id, &fresh)) {
                    j.t = fresh;
                    player_server_url(&j.t, converted, 0, url, sizeof url);
                    done = fetch(url, path, &status, &bytes);
                } else if (status == 404) {
                    gone = 1;
                }
            }
            app_log("offline: %s %s (HTTP %ld, %lld bytes)", j.t.title, done ? "saved" : "failed", status, bytes);
            autotest_trace("offline: %s %s (HTTP %ld, %lld bytes)", j.t.title, done ? "saved" : "failed", status, bytes);
            if (done) {
                pthread_mutex_lock(&lock);
                if (find_saved(j.t.id) < 0) {
                    if (nsaved == saved_cap) {
                        saved_cap = saved_cap ? saved_cap * 2 : 64;
                        saved = realloc(saved, (size_t)saved_cap * sizeof *saved);
                    }
                    saved_t s;
                    memset(&s, 0, sizeof s);
                    s.t = j.t;
                    s.t.stream[0] = 0;
                    s.flac = flac;
                    s.bytes = bytes;
                    saved[nsaved++] = s;
                }
                save_index();
                pthread_mutex_unlock(&lock);
            }
        }

        pthread_mutex_lock(&lock);
        // The first entry is still this one (unless its collection was removed meanwhile).
        if (nqueue && !strcmp(queue[0].t.id, j.t.id) && !strcmp(queue[0].art, j.art) && !strcmp(queue[0].coll, j.coll)) {
            if (!done && !gone && ++queue[0].tries < 3) {
                // Once more later: to the end of the queue.
                job_t again = queue[0];
                memmove(queue, queue + 1, (size_t)(nqueue - 1) * sizeof *queue);
                queue[nqueue - 1] = again;
            } else {
                if (!done) {
                    int c = find_coll(j.coll);
                    if (c >= 0)
                        colls[c].failed++;
                }
                memmove(queue, queue + 1, (size_t)(nqueue - 1) * sizeof *queue);
                nqueue--;
            }
        }
        current[0] = 0;
        version++;
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}

void offline_init(void)
{
    mkdir(APP_DIR, 0777);
    mkdir(DIR, 0777);
    mkdir(ART_DIR, 0777);
    pthread_mutex_lock(&lock);
    load_index();
    pthread_mutex_unlock(&lock);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    pthread_create(&t, &attr, worker, NULL);
    pthread_attr_destroy(&attr);
}

int offline_track_file(const char *track_id, char *path, size_t size, int *flac)
{
    pthread_mutex_lock(&lock);
    int i = find_saved(track_id);
    if (i >= 0) {
        file_of(saved[i].t.id, saved[i].flac, path, size);
        if (flac)
            *flac = saved[i].flac;
    }
    pthread_mutex_unlock(&lock);
    return i >= 0;
}

int offline_has(const char *track_id)
{
    pthread_mutex_lock(&lock);
    int i = find_saved(track_id);
    pthread_mutex_unlock(&lock);
    return i >= 0;
}

int offline_art_file(const char *art_id, int size, char *path, size_t n)
{
    art_file_of(art_id, size, path, n);
    return exists(path);
}

static void push_job(const cat_track_t *t, const char *art, const char *coll)
{
    if (nqueue == queue_cap) {
        queue_cap = queue_cap ? queue_cap * 2 : 64;
        queue = realloc(queue, (size_t)queue_cap * sizeof *queue);
    }
    job_t *j = &queue[nqueue++];
    memset(j, 0, sizeof(*j));
    if (t)
        j->t = *t;
    snprintf(j->art, sizeof j->art, "%s", art ? art : "");
    snprintf(j->coll, sizeof j->coll, "%s", coll);
}

// Songs no collection has any more: their files go. Under `lock`.
static void drop_orphans(void)
{
    for (int i = nsaved - 1; i >= 0; i--) {
        int used = 0;
        for (int c = 0; c < ncolls && !used; c++)
            for (int k = 0; k < colls[c].n && !used; k++)
                used = !strcmp(colls[c].ids[k], saved[i].t.id);
        if (used)
            continue;
        char path[160];
        file_of(saved[i].t.id, saved[i].flac, path, sizeof path);
        remove(path);
        saved[i] = saved[--nsaved];
    }
}

void offline_download(const char *kind, const char *id, const char *title, const char *sub, const char *art,
                      const cat_track_t *tracks, int count)
{
    pthread_mutex_lock(&lock);
    int c = find_coll(id);
    if (c < 0) {
        if (ncolls == colls_cap) {
            colls_cap = colls_cap ? colls_cap * 2 : 16;
            colls = realloc(colls, (size_t)colls_cap * sizeof *colls);
        }
        c = ncolls++;
        memset(&colls[c], 0, sizeof colls[c]);
    }
    coll_t *k = &colls[c];
    free(k->ids);
    snprintf(k->kind, sizeof k->kind, "%s", kind);
    snprintf(k->id, sizeof k->id, "%s", id);
    snprintf(k->title, sizeof k->title, "%s", title);
    snprintf(k->sub, sizeof k->sub, "%s", sub ? sub : "");
    snprintf(k->art, sizeof k->art, "%s", art && art[0] ? art : count ? tracks[0].art : "");
    k->ids = count ? calloc((size_t)count, sizeof *k->ids) : NULL;
    k->n = 0;
    k->failed = 0;
    for (int i = 0; i < count && k->ids; i++)
        snprintf(k->ids[k->n++], 40, "%s", tracks[i].id);
    // Covers first (small), then the songs not on the card yet.
    char seen[64][40];
    int nseen = 0;
    if (k->art[0]) {
        push_job(NULL, k->art, id);
        snprintf(seen[nseen++], 40, "%s", k->art);
    }
    for (int i = 0; i < count; i++) {
        int dup = !tracks[i].art[0];
        for (int s = 0; s < nseen && !dup; s++)
            dup = !strcmp(seen[s], tracks[i].art);
        if (!dup && nseen < 64) {
            push_job(NULL, tracks[i].art, id);
            snprintf(seen[nseen++], 40, "%s", tracks[i].art);
        }
    }
    for (int i = 0; i < count; i++)
        if (find_saved(tracks[i].id) < 0)
            push_job(&tracks[i], NULL, id);
    drop_orphans();
    app_log("offline: %s %s asked: %d songs", kind, id, count);
    save_index();
    card_full = 0;
    version++;
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
}

void offline_remove(const char *id)
{
    pthread_mutex_lock(&lock);
    int c = find_coll(id);
    if (c >= 0) {
        free(colls[c].ids);
        colls[c] = colls[--ncolls];
        // Its songs still waiting: no more (the one downloading now finishes, then goes as an orphan next time).
        int w = 0;
        for (int i = 0; i < nqueue; i++)
            if (i == 0 || strcmp(queue[i].coll, id) != 0)
                queue[w++] = queue[i];
        nqueue = w;
        drop_orphans();
        save_index();
        version++;
    }
    pthread_mutex_unlock(&lock);
}

int offline_state(const char *id, int *done, int *total, int *failed)
{
    pthread_mutex_lock(&lock);
    int c = find_coll(id), state = 0;
    *done = *total = *failed = 0;
    if (c >= 0) {
        *total = colls[c].n;
        for (int k = 0; k < colls[c].n; k++)
            if (find_saved(colls[c].ids[k]) >= 0)
                (*done)++;
        *failed = colls[c].failed;
        int waiting = 0;
        for (int i = 0; i < nqueue && !waiting; i++)
            waiting = !strcmp(queue[i].coll, id) && queue[i].t.id[0];
        state = waiting ? 1 : 2;
    }
    pthread_mutex_unlock(&lock);
    return state;
}

void offline_list(cat_list_t *out)
{
    cat_list_init(out, LIST_OFFLINE, NULL, NULL);
    pthread_mutex_lock(&lock);
    cat_row_t r;
    if (nsaved) {
        memset(&r, 0, sizeof r);
        r.kind = ROW_PLAYLIST;
        r.track = -1;
        snprintf(r.id, sizeof r.id, "*");
        snprintf(r.title, sizeof r.title, "%s", T(T_ALL_DOWNLOADED));
        snprintf(r.sub, sizeof r.sub, T(T_N_TRACKS), nsaved);
        cat_list_add_row(out, &r);
    }
    for (int i = ncolls - 1; i >= 0; i--) {
        memset(&r, 0, sizeof r);
        r.kind = !strcmp(colls[i].kind, "album") ? ROW_ALBUM : ROW_PLAYLIST;
        r.track = -1;
        snprintf(r.id, sizeof r.id, "%s", colls[i].id);
        snprintf(r.title, sizeof r.title, "%s", colls[i].title);
        int have = 0;
        for (int k = 0; k < colls[i].n; k++)
            if (find_saved(colls[i].ids[k]) >= 0)
                have++;
        if (have < colls[i].n)
            snprintf(r.sub, sizeof r.sub, T(T_DOWNLOADING), have, colls[i].n);
        else
            snprintf(r.sub, sizeof r.sub, "%s", colls[i].sub);
        snprintf(r.art, sizeof r.art, "%s", colls[i].art);
        cat_list_add_row(out, &r);
    }
    pthread_mutex_unlock(&lock);
    out->loaded = 1;
    out->total = out->count;
}

void offline_list_tracks(const char *id, cat_list_t *out)
{
    cat_list_init(out, LIST_OFFLINE_TRACKS, id, NULL);
    pthread_mutex_lock(&lock);
    if (!strcmp(id, "*")) {
        for (int i = 0; i < nsaved; i++)
            cat_list_add_track(out, &saved[i].t);
    } else {
        int c = find_coll(id);
        for (int k = 0; c >= 0 && k < colls[c].n; k++) {
            int s = find_saved(colls[c].ids[k]);
            if (s >= 0)
                cat_list_add_track(out, &saved[s].t);
        }
    }
    pthread_mutex_unlock(&lock);
    out->loaded = 1;
    out->total = out->ntracks;
}

int offline_count(long long *bytes)
{
    pthread_mutex_lock(&lock);
    int n = nsaved;
    if (bytes) {
        *bytes = 0;
        for (int i = 0; i < nsaved; i++)
            *bytes += saved[i].bytes;
    }
    pthread_mutex_unlock(&lock);
    return n;
}

unsigned offline_version(void)
{
    pthread_mutex_lock(&lock);
    unsigned v = version;
    pthread_mutex_unlock(&lock);
    return v;
}

int offline_activity(char *title, size_t size, int *full)
{
    pthread_mutex_lock(&lock);
    int songs = 0;
    for (int i = 0; i < nqueue; i++)
        if (queue[i].t.id[0])
            songs++;
    snprintf(title, size, "%s", current);
    if (full)
        *full = card_full;
    pthread_mutex_unlock(&lock);
    return songs;
}
