#include "sync.h"
#include "clock.h"
#include "player.h"

#include <pthread.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../third_party/cjson/cJSON.h"

#include "autotest.h"
#include "offline.h"
#include "stream.h"
#include "strings.h"
#include "audio_out.h"
#include "log.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#include "../third_party/dr_libs/dr_flac.h"
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "../third_party/dr_libs/dr_mp3.h"

#define CLIENT "Arcanist Player for PS4"
// Samples a channel per output: 1024 (23 ms at 44.1 kHz).
#define GRAIN 1024
// A track kept whole in memory at most this big; a bigger file is asked converted (MP3 at 320 kbit/s).
#define LIMIT (32u * 1024 * 1024)
#define CONVERTED "format=MP3&maxBitRate=320"
// The queue at most (a long list plays this many from where it starts).
#define MAX_QUEUE 2000
// Past this far into a track, "previous" starts it again.
#define RESTART_MS 3000
// The visualizer's samples.
#define RING 4096

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;

// ── Shared with the audio thread (under `lock`).
static cat_track_t *queue;
static int *order; // play order: order[pos] is the queue's index
static int qcount, pos;
static unsigned gen;      // up when what should play changes (another track, or the same again)
static int seek_ms = -1;  // asked, not yet done
static int paused, at_end;
static int shuffle_on;
static repeat_t repeat_mode;
static stream_t *current;  // what the audio thread reads (cancelled to wake it)
static player_state_t st;

static int offline_mode;
static float ring[RING];
static unsigned ring_at;
static int ring_live;

static uint32_t rnd_state = 0x9e3779b9u;

static uint32_t rnd(void)
{
    // xorshift32, seeded from the clock once.
    if (rnd_state == 0x9e3779b9u)
        rnd_state ^= (uint32_t)clock_us();
    rnd_state ^= rnd_state << 13;
    rnd_state ^= rnd_state >> 17;
    rnd_state ^= rnd_state << 5;
    return rnd_state;
}

// The play order: the queue's order, or shuffled with `first` (a queue index) first. Under `lock`.
static void make_order(int first)
{
    for (int i = 0; i < qcount; i++)
        order[i] = i;
    if (!shuffle_on || qcount < 2) {
        pos = first < 0 ? 0 : first;
        return;
    }
    for (int i = qcount - 1; i > 0; i--) {
        int j = (int)(rnd() % (uint32_t)(i + 1));
        int t = order[i];
        order[i] = order[j];
        order[j] = t;
    }
    if (first >= 0)
        for (int i = 0; i < qcount; i++)
            if (order[i] == first) {
                order[i] = order[0];
                order[0] = first;
                break;
            }
    pos = 0;
}

// Something else plays now: the audio thread lets go of what it reads. Under `lock`.
static void restart(void)
{
    gen++;
    seek_ms = -1;
    at_end = 0;
    if (current)
        stream_cancel(current);
    pthread_cond_broadcast(&wake);
}

void player_play(const cat_track_t *tracks, int count, int start, int shuffle)
{
    if (count <= 0)
        return;
    // A long list: the part from where it starts.
    int from = 0;
    if (count > MAX_QUEUE && start > 0) {
        from = start;
        if (from + MAX_QUEUE > count)
            from = count - MAX_QUEUE;
        start -= from;
    }
    int n = count - from < MAX_QUEUE ? count - from : MAX_QUEUE;
    cat_track_t *q = malloc((size_t)n * sizeof *q);
    int *o = malloc((size_t)n * sizeof *o);
    if (!q || !o) {
        free(q);
        free(o);
        return;
    }
    memcpy(q, tracks + from, (size_t)n * sizeof *q);
    pthread_mutex_lock(&lock);
    free(queue);
    free(order);
    queue = q;
    order = o;
    qcount = n;
    shuffle_on = shuffle;
    make_order(start < 0 && shuffle ? (int)(rnd() % (uint32_t)n) : start < 0 ? 0 : start);
    paused = 0;
    st.error[0] = 0;
    restart();
    pthread_mutex_unlock(&lock);
}

void player_add(const cat_track_t *tracks, int count, int next)
{
    if (count <= 0)
        return;
    pthread_mutex_lock(&lock);
    if (!qcount) {
        pthread_mutex_unlock(&lock);
        player_play(tracks, count, 0, 0);
        return;
    }
    if (qcount + count > MAX_QUEUE)
        count = MAX_QUEUE - qcount;
    cat_track_t *q = count > 0 ? realloc(queue, (size_t)(qcount + count) * sizeof *q) : NULL;
    if (q)
        queue = q;
    int *o = q ? realloc(order, (size_t)(qcount + count) * sizeof *o) : NULL;
    if (q && o) {
        order = o;
        memcpy(queue + qcount, tracks, (size_t)count * sizeof *queue);
        // Into the play order after the current one, or at its end.
        int at = next ? pos + 1 : qcount;
        memmove(order + at + count, order + at, (size_t)(qcount - at) * sizeof *order);
        for (int i = 0; i < count; i++)
            order[at + i] = qcount + i;
        qcount += count;
        if (at_end) {
            // It had finished: the added ones play.
            pos = at;
            restart();
        }
    }
    pthread_mutex_unlock(&lock);
}

void player_toggle(void)
{
    pthread_mutex_lock(&lock);
    if (at_end && qcount) {
        pos = 0;
        paused = 0;
        restart();
    } else {
        paused = !paused;
    }
    pthread_cond_broadcast(&wake);
    pthread_mutex_unlock(&lock);
}

void player_next(void)
{
    pthread_mutex_lock(&lock);
    if (qcount) {
        pos = pos + 1 < qcount ? pos + 1 : 0;
        paused = 0;
        restart();
    }
    pthread_mutex_unlock(&lock);
}

void player_prev(void)
{
    pthread_mutex_lock(&lock);
    if (qcount) {
        if (st.position_ms > RESTART_MS || pos == 0) {
            seek_ms = 0;
            if (at_end)
                restart();
        } else {
            pos--;
            restart();
        }
        paused = 0;
        pthread_cond_broadcast(&wake);
    }
    pthread_mutex_unlock(&lock);
}

void player_jump(int index)
{
    pthread_mutex_lock(&lock);
    if (index >= 0 && index < qcount) {
        pos = index;
        paused = 0;
        restart();
    }
    pthread_mutex_unlock(&lock);
}

// Under no lock: every queued copy of the track.
static void mark_starred(const char *id, int starred)
{
    pthread_mutex_lock(&lock);
    for (int i = 0; i < qcount; i++)
        if (!strcmp(queue[i].id, id))
            queue[i].starred = starred;
    if (!strcmp(st.track.id, id))
        st.track.starred = starred;
    pthread_mutex_unlock(&lock);
}

typedef struct {
    char id[40];
    int starred;
} star_t;

static void *send_star(void *arg)
{
    star_t *s = arg;
    char err[160] = "";
    if (arc_star(s->id, s->starred, err, sizeof err) != ARC_OK) {
        app_printf("player: starring failed (%s)\n", err);
        mark_starred(s->id, !s->starred);
    }
    free(s);
    return NULL;
}

void player_star(const char *track_id, int starred)
{
    star_t *s = calloc(1, sizeof *s);
    if (!s)
        return;
    snprintf(s->id, sizeof s->id, "%s", track_id);
    s->starred = starred;
    mark_starred(s->id, starred);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    if (pthread_create(&t, &attr, send_star, s) != 0)
        free(s);
    pthread_attr_destroy(&attr);
}

void player_seek(int ms)
{
    pthread_mutex_lock(&lock);
    if (qcount && !at_end) {
        // Taken between two outputs: converted audio is asked again from there, a file is sought in what came.
        seek_ms = ms < 0 ? 0 : ms;
        pthread_cond_broadcast(&wake);
    }
    pthread_mutex_unlock(&lock);
}

void player_seek_by(int ms)
{
    pthread_mutex_lock(&lock);
    if (qcount && !at_end) {
        int from = seek_ms >= 0 ? seek_ms : st.position_ms;
        int to = from + ms;
        if (to < 0)
            to = 0;
        if (st.duration_ms > 0 && to > st.duration_ms - 1000)
            to = st.duration_ms - 1000;
        seek_ms = to;
        // Shown at once, before the audio thread gets there.
        st.position_ms = to;
        pthread_cond_broadcast(&wake);
    }
    pthread_mutex_unlock(&lock);
}

const char *player_format_name(const char *format)
{
    static const struct {
        const char *server, *name;
    } names[] = { { "MPEG", "MP3" }, { "MPEG-4", "AAC" }, { "OGG", "Ogg Vorbis" }, { "OPUS", "Opus" } };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(format, names[i].server))
            return names[i].name;
    return format;
}

void player_set_shuffle(int on)
{
    pthread_mutex_lock(&lock);
    if (shuffle_on != on && qcount) {
        int now = order[pos];
        shuffle_on = on;
        make_order(now);
        if (!on)
            pos = now;
    }
    shuffle_on = on;
    st.shuffle = on;
    pthread_mutex_unlock(&lock);
}

void player_cycle_repeat(void)
{
    pthread_mutex_lock(&lock);
    repeat_mode = repeat_mode == REPEAT_OFF ? REPEAT_ALL : repeat_mode == REPEAT_ALL ? REPEAT_ONE : REPEAT_OFF;
    pthread_mutex_unlock(&lock);
}

void player_stop(void)
{
    pthread_mutex_lock(&lock);
    free(queue);
    free(order);
    queue = NULL;
    order = NULL;
    qcount = pos = 0;
    paused = 0;
    restart();
    memset(&st, 0, sizeof st);
    pthread_mutex_unlock(&lock);
}

void player_get(player_state_t *out)
{
    pthread_mutex_lock(&lock);
    *out = st;
    out->has = qcount > 0;
    out->playing = qcount > 0 && !paused && !at_end;
    out->index = pos;
    out->count = qcount;
    out->shuffle = shuffle_on;
    out->repeat = repeat_mode;
    out->format = player_format_name(out->track.format);
    pthread_mutex_unlock(&lock);
}

int player_queue(int from, int n, cat_track_t *out)
{
    pthread_mutex_lock(&lock);
    int k = 0;
    for (int i = from; i < qcount && k < n; i++)
        if (i >= 0)
            out[k++] = queue[order[i]];
    pthread_mutex_unlock(&lock);
    return k;
}

int player_window(float *out, int n)
{
    pthread_mutex_lock(&lock);
    int live = ring_live;
    if (live)
        for (int i = 0; i < n; i++)
            out[i] = ring[(ring_at + RING - (unsigned)n + (unsigned)i) % RING];
    pthread_mutex_unlock(&lock);
    return live;
}

// ── Play reports (POST /plays), each on a short thread of its own.

#define SAVED_PLAYS APP_DIR "/plays.json"
static pthread_mutex_t plays_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    char id[40];
    int ms;
    char at[32]; // when it started, UTC ("2026-11-14T21:04:05Z"), or "" for now
    int saved;   // send what plays.json holds instead
} report_t;

static void utc_now(char *out, size_t size)
{
    // The console's clock is local time (no time zone in the system settings an app can read): it's sent as it is,
    // which the server takes as UTC. Before 2001 the clock was never set: "" (the server's own time).
    time_t now = time(NULL);
    struct tm t;
    if (!gmtime_r(&now, &t) || t.tm_year + 1900 < 2001) {
        out[0] = 0;
        return;
    }
    snprintf(out, size, "%04d-%02d-%02dT%02d:%02d:%02dZ", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
}

static arc_result_t post_play(const char *id, int ms, const char *at)
{
    char body[260], err[128], when[48];
    if (at && at[0])
        snprintf(when, sizeof when, "\"%s\"", at);
    else
        snprintf(when, sizeof when, "null");
    snprintf(body, sizeof body, "{\"trackId\":\"%s\",\"playedMs\":%d,\"playedAt\":%s,\"client\":\"" CLIENT "\"}", id, ms, when);
    arc_result_t r = arc_api("POST", "/plays", body, NULL, err, sizeof err);
    if (r != ARC_OK)
        app_printf("player: reporting a play failed (%s)\n", err);
    return r;
}

// One line a play: "<trackId> <ms> <startedAt>".
static void keep_play(const report_t *r)
{
    pthread_mutex_lock(&plays_lock);
    FILE *f = fopen(SAVED_PLAYS, "ab");
    if (f) {
        fprintf(f, "%s %d %s\n", r->id, r->ms, r->at[0] ? r->at : "-");
        fclose(f);
    }
    pthread_mutex_unlock(&plays_lock);
}

static void send_saved(void)
{
    pthread_mutex_lock(&plays_lock);
    FILE *f = fopen(SAVED_PLAYS, "rb");
    if (!f) {
        pthread_mutex_unlock(&plays_lock);
        return;
    }
    char line[160];
    char *left = NULL;
    size_t left_len = 0;
    int sent = 0, stop = 0;
    while (fgets(line, sizeof line, f)) {
        char id[40], at[40];
        int ms = 0;
        if (sscanf(line, "%39s %d %39s", id, &ms, at) != 3)
            continue;
        if (!stop && post_play(id, ms, strcmp(at, "-") ? at : NULL) != ARC_UNREACHABLE) {
            sent++;
            continue;
        }
        // The server went away again: the rest waits.
        stop = 1;
        size_t n = strlen(line);
        char *grown = realloc(left, left_len + n + 1);
        if (!grown)
            break;
        left = grown;
        memcpy(left + left_len, line, n + 1);
        left_len += n;
    }
    fclose(f);
    remove(SAVED_PLAYS);
    if (left_len) {
        f = fopen(SAVED_PLAYS, "wb");
        if (f) {
            fwrite(left, 1, left_len, f);
            fclose(f);
        }
    }
    free(left);
    pthread_mutex_unlock(&plays_lock);
    if (sent)
        app_printf("player: %d plays heard offline reported\n", sent);
}

static void *send_report(void *arg)
{
    report_t *r = arg;
    if (r->saved) {
        send_saved();
    } else if (offline_mode || post_play(r->id, r->ms, r->at) == ARC_UNREACHABLE) {
        keep_play(r);
    }
    free(r);
    return NULL;
}

static void start_report(report_t *r)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    if (pthread_create(&t, &attr, send_report, r) != 0)
        free(r);
    pthread_attr_destroy(&attr);
}

static void report(const char *id, int ms, const char *started)
{
    if (ms < 1000 || !id[0])
        return;
    report_t *r = calloc(1, sizeof *r);
    if (!r)
        return;
    snprintf(r->id, sizeof r->id, "%s", id);
    snprintf(r->at, sizeof r->at, "%s", started);
    r->ms = ms;
    start_report(r);
}

void player_send_saved_plays(void)
{
    report_t *r = calloc(1, sizeof *r);
    if (!r)
        return;
    r->saved = 1;
    start_report(r);
}

void player_set_offline(int offline)
{
    pthread_mutex_lock(&lock);
    offline_mode = offline;
    pthread_mutex_unlock(&lock);
}

// ── The audio thread.

typedef struct {
    stream_t *s;
    size_t pos;
} source_t;

static size_t src_read(void *user, void *out, size_t n)
{
    source_t *c = user;
    size_t k = stream_read(c->s, c->pos, out, n);
    c->pos += k;
    return k;
}

static int src_seek(source_t *c, int offset, int origin)
{
    long long to;
    if (origin == 0) {
        to = offset;
    } else if (origin == 1) {
        to = (long long)c->pos + offset;
    } else {
        size_t total = stream_total(c->s);
        if (!total)
            return 0;
        to = (long long)total + offset;
    }
    if (to < 0)
        return 0;
    c->pos = (size_t)to;
    return 1;
}

static drflac_bool32 flac_seek(void *user, int offset, drflac_seek_origin origin)
{
    return src_seek(user, offset, origin == DRFLAC_SEEK_SET ? 0 : origin == DRFLAC_SEEK_CUR ? 1 : 2);
}

static drflac_bool32 flac_tell(void *user, drflac_int64 *cursor)
{
    *cursor = (drflac_int64)((source_t *)user)->pos;
    return DRFLAC_TRUE;
}

static drmp3_bool32 mp3_seek(void *user, int offset, drmp3_seek_origin origin)
{
    return src_seek(user, offset, origin == DRMP3_SEEK_SET ? 0 : origin == DRMP3_SEEK_CUR ? 1 : 2);
}

static drmp3_bool32 mp3_tell(void *user, drmp3_int64 *cursor)
{
    *cursor = (drmp3_int64)((source_t *)user)->pos;
    return DRMP3_TRUE;
}

typedef struct {
    int flac;
    drflac *f;
    drmp3 m;
    source_t src;
    stream_t *s;
    int rate, channels;
    int converted;
    int local;   // from the memory card
    int base_ms; // where the stream starts in the track (converted from an offset)
} decoder_t;

// The next track downloading while one plays.
static struct {
    stream_t *s;
    char id[40];
    char url[700];
} ahead;

// The server names MP3 files "MPEG".
static int is_mp3(const char *format)
{
    return !strcmp(format, "MPEG") || !strcmp(format, "MP3");
}

int player_plays_as_is(const cat_track_t *t)
{
    int rate_ok = t->sample_rate == 0 || t->sample_rate <= 48000;
    int size_ok = t->size > 0 && (unsigned long long)t->size <= LIMIT;
    return rate_ok && size_ok && (!strcmp(t->format, "FLAC") || is_mp3(t->format));
}

void player_server_url(const cat_track_t *t, int converted, int offset_ms, char *out, size_t size)
{
    char base[600];
    arc_url(t->stream, base, sizeof base);
    const char *sep = strchr(base, '?') ? "&" : "?";
    if (!converted)
        snprintf(out, size, "%s", base);
    else if (offset_ms > 0)
        snprintf(out, size, "%s%s" CONVERTED "&timeOffset=%d.%03d", base, sep, offset_ms / 1000, offset_ms % 1000);
    else
        snprintf(out, size, "%s%s" CONVERTED, base, sep);
}

static void decoder_close(decoder_t *d)
{
    autotest_trace("decoder_close flac=%d rate=%d s=%p", d->flac, d->rate, (void *)d->s);
    if (d->f)
        drflac_close(d->f);
    else if (d->s && !d->flac && d->rate)
        drmp3_uninit(&d->m);
    d->f = NULL;
    d->rate = 0;
    if (d->s) {
        pthread_mutex_lock(&lock);
        if (current == d->s)
            current = NULL;
        pthread_mutex_unlock(&lock);
        stream_close(d->s);
        autotest_trace("decoder_close: stream closed");
    }
    d->s = NULL;
}

// Where a track's audio comes from: the memory card when it was downloaded ("file:…", *local), else the server (as it
// is, or converted from `offset_ms`). *flac: decoded as FLAC. False offline when it isn't on the card.
static int source(const cat_track_t *t, int converted, int offset_ms, char *url, size_t size, int *flac, int *local)
{
    char path[200];
    int f = 0;
    if (offline_track_file(t->id, path, sizeof path, &f)) {
        snprintf(url, size, "file:%s", path);
        *flac = f;
        *local = 1;
        return 1;
    }
    *local = 0;
    pthread_mutex_lock(&lock);
    int off = offline_mode;
    pthread_mutex_unlock(&lock);
    if (off)
        return 0;
    *flac = !converted && !strcmp(t->format, "FLAC");
    player_server_url(t, converted, converted ? offset_ms : 0, url, size);
    return 1;
}

// Opens a track's audio from `offset_ms` (converted: asked from there; a file: sought after opening). False when it
// can't play (err says why).
static int decoder_open(decoder_t *d, const cat_track_t *t, int converted, int offset_ms, unsigned my_gen, char *err, size_t errlen)
{
    memset(d, 0, sizeof(*d));
    char url[700];
    int local = 0;
    if (!source(t, converted, offset_ms, url, sizeof url, &d->flac, &local)) {
        snprintf(err, errlen, "%s", T(T_NOT_DOWNLOADED));
        return 0;
    }
    if (local)
        converted = 0;
    d->converted = converted;
    d->local = local;
    autotest_trace("decoder_open %s converted=%d offset=%d", t->title, converted, offset_ms);
    if (ahead.s && !strcmp(ahead.id, t->id) && !strcmp(ahead.url, url)) {
        d->s = ahead.s;
        ahead.s = NULL;
    } else {
        d->s = stream_open(url, converted ? 3 * LIMIT / 2 : LIMIT);
    }
    if (!d->s) {
        snprintf(err, errlen, "no memory");
        return 0;
    }
    pthread_mutex_lock(&lock);
    if (gen != my_gen) {
        pthread_mutex_unlock(&lock);
        decoder_close(d);
        return 0;
    }
    current = d->s;
    pthread_mutex_unlock(&lock);
    d->src.s = d->s;
    d->src.pos = 0;
    int ok;
    if (d->flac) {
        d->f = drflac_open(src_read, flac_seek, flac_tell, &d->src, NULL);
        ok = d->f != NULL;
        if (ok) {
            d->rate = (int)d->f->sampleRate;
            d->channels = d->f->channels;
        }
    } else {
        ok = drmp3_init(&d->m, src_read, mp3_seek, mp3_tell, NULL, &d->src, NULL);
        if (ok) {
            d->rate = (int)d->m.sampleRate;
            d->channels = (int)d->m.channels;
        }
    }
    autotest_trace("decoder_open: init %s rate=%d ch=%d", ok ? "ok" : "failed", d->rate, d->channels);
    if (!ok) {
        long status = 0;
        char why[128];
        int state = stream_state(d->s, &status, why, sizeof why);
        if (state < 0 && local)
            snprintf(err, errlen, "%s", why);
        else if (state < 0 && status)
            snprintf(err, errlen, "HTTP %ld", status);
        else if (state < 0)
            snprintf(err, errlen, "%s", why);
        else
            snprintf(err, errlen, "unreadable %s", converted ? "MP3" : t->format);
        d->rate = 0;
        decoder_close(d);
        return 0;
    }
    if (converted) {
        d->base_ms = offset_ms;
    } else if (offset_ms > 0) {
        drflac_uint64 frame = (drflac_uint64)offset_ms * (drflac_uint64)d->rate / 1000;
        if (d->flac)
            drflac_seek_to_pcm_frame(d->f, frame);
        else
            drmp3_seek_to_pcm_frame(&d->m, frame);
        d->base_ms = 0;
    }
    return 1;
}

// Frames decoded into `out` (stereo); 0 at the end.
static int decode(decoder_t *d, int16_t *out, int frames)
{
    static int16_t tmp[GRAIN * 8];
    int ch = d->channels < 1 ? 1 : d->channels > 8 ? 8 : d->channels;
    int16_t *dst = ch == 2 ? out : tmp;
    drflac_uint64 n = d->flac ? drflac_read_pcm_frames_s16(d->f, (drflac_uint64)frames, dst)
                              : drmp3_read_pcm_frames_s16(&d->m, (drmp3_uint64)frames, dst);
    if (ch == 1) {
        for (drflac_uint64 i = 0; i < n; i++)
            out[2 * i] = out[2 * i + 1] = tmp[i];
    } else if (ch > 2) {
        // The front pair.
        for (drflac_uint64 i = 0; i < n; i++) {
            out[2 * i] = tmp[i * ch];
            out[2 * i + 1] = tmp[i * ch + 1];
        }
    }
    return (int)n;
}

// The track after the one at `p` in play order, or -1 (under `lock`).
static int after(int p)
{
    if (repeat_mode == REPEAT_ONE)
        return p;
    if (p + 1 < qcount)
        return p + 1;
    return repeat_mode == REPEAT_ALL && qcount ? 0 : -1;
}

typedef enum { ENDED, CHANGED, FAILED } outcome_t;

static outcome_t play_one(cat_track_t *t, unsigned my_gen, int start_ms, int *listened_ms, char *err, size_t errlen)
{
    static int16_t pcm[GRAIN * 2];
    decoder_t d;
    int converted = !player_plays_as_is(t);
    int opened = decoder_open(&d, t, converted, start_ms, my_gen, err, errlen);
    if (!opened && strstr(err, "HTTP 4") && cat_track_fetch(t->id, t)) {
        // The link expired (or the file moved): once more with a fresh one.
        converted = !player_plays_as_is(t);
        opened = decoder_open(&d, t, converted, start_ms, my_gen, err, errlen);
    }
    if (!opened) {
        pthread_mutex_lock(&lock);
        int changed = gen != my_gen;
        pthread_mutex_unlock(&lock);
        return changed ? CHANGED : FAILED;
    }
    audio_out_rate(d.rate);
    pthread_mutex_lock(&lock);
    st.converted = d.converted;
    st.local = d.local;
    st.duration_ms = t->duration_ms;
    st.position_ms = start_ms;
    pthread_mutex_unlock(&lock);
    app_printf("player: %s (%s%s, %d Hz, %d ch)\n", t->title, d.local ? "on the card, " : d.converted ? "converted from " : "", t->format, d.rate,
           d.channels);

    unsigned long long frames = 0; // decoded since the stream's start (or the last seek)
    int pos_ms = start_ms;
    outcome_t out = ENDED;
    for (;;) {
        pthread_mutex_lock(&lock);
        while (paused && gen == my_gen && seek_ms < 0 && !app_quitting) {
            ring_live = 1;
            memset(ring, 0, sizeof ring);
            // Silence: the voices would otherwise go round what they last had.
            audio_out_stop();
            cond_wait_ms(&wake, &lock, 50);
        }
        int changed = gen != my_gen, seek = seek_ms;
        seek_ms = -1;
        pthread_mutex_unlock(&lock);
        if (changed) {
            out = CHANGED;
            break;
        }
        if (seek >= 0) {
            autotest_trace("seek %d", seek);
            if (t->duration_ms > 0 && seek > t->duration_ms - 500)
                seek = t->duration_ms - 500;
            if (d.converted) {
                // Converted audio can't be sought: asked again from there.
                decoder_close(&d);
                if (!decoder_open(&d, t, 1, seek, my_gen, err, errlen)) {
                    pthread_mutex_lock(&lock);
                    out = gen != my_gen ? CHANGED : FAILED;
                    pthread_mutex_unlock(&lock);
                    return out;
                }
                audio_out_rate(d.rate);
            } else {
                drflac_uint64 frame = (drflac_uint64)seek * (drflac_uint64)d.rate / 1000;
                if (d.flac)
                    drflac_seek_to_pcm_frame(d.f, frame);
                else
                    drmp3_seek_to_pcm_frame(&d.m, frame);
                d.base_ms = seek;
            }
            frames = 0;
            if (!d.converted)
                d.base_ms = seek;
            pos_ms = seek;
        }
        pthread_mutex_lock(&lock);
        st.buffering = stream_state(d.s, NULL, NULL, 0) == 0 && stream_received(d.s) < d.src.pos + 64 * 1024;
        pthread_mutex_unlock(&lock);
        int n = decode(&d, pcm, GRAIN);
        if (n <= 0) {
            long status = 0;
            char why[128];
            int state = stream_state(d.s, &status, why, sizeof why);
            pthread_mutex_lock(&lock);
            int moved = gen != my_gen || seek_ms >= 0;
            pthread_mutex_unlock(&lock);
            if (moved)
                continue;
            if (state < 0 && strcmp(why, "too big") != 0) {
                snprintf(err, errlen, "%s", status ? "the download broke off" : why);
                out = frames > 0 ? ENDED : FAILED;
            }
            break;
        }
        if (n < GRAIN)
            memset(pcm + n * 2, 0, (size_t)(GRAIN - n) * 2 * sizeof(int16_t));
        audio_out_write(pcm, GRAIN);
        frames += (unsigned long long)n;
        *listened_ms += n * 1000 / d.rate;
        pos_ms = d.base_ms + (int)(frames * 1000ull / (unsigned long long)d.rate);
        pthread_mutex_lock(&lock);
        st.position_ms = pos_ms;
        st.buffering = 0;
        for (int i = 0; i < n; i++)
            ring[(ring_at + (unsigned)i) % RING] = (pcm[2 * i] + pcm[2 * i + 1]) * (1.0f / 65536.0f);
        ring_at = (ring_at + (unsigned)n) % RING;
        ring_live = 1;
        // Download the next one once this one is all here.
        int next = after(pos);
        cat_track_t upcoming;
        int want_ahead = !ahead.s && next >= 0 && next != pos && stream_state(d.s, NULL, NULL, 0) == 1;
        if (want_ahead)
            upcoming = queue[order[next]];
        pthread_mutex_unlock(&lock);
        int fl, lo;
        if (want_ahead && source(&upcoming, !player_plays_as_is(&upcoming), 0, ahead.url, sizeof ahead.url, &fl, &lo)) {
            snprintf(ahead.id, sizeof ahead.id, "%s", upcoming.id);
            ahead.s = stream_open(ahead.url, lo || player_plays_as_is(&upcoming) ? LIMIT : 3 * LIMIT / 2);
        }
    }
    decoder_close(&d);
    return out;
}

static void *audio(void *unused)
{
    (void)unused;
    if (!audio_out_open()) {
        app_printf("player: no audio output\n");
        return NULL;
    }
    app_thread_enter();
    int failures = 0;
    for (;;) {
        pthread_mutex_lock(&lock);
        while (!qcount || at_end) {
            ring_live = 0;
            audio_out_stop();
            if (app_quitting) {
                pthread_mutex_unlock(&lock);
                // The next song's download, if one runs, ends too (stream_close waits for its thread).
                if (ahead.s) {
                    stream_close(ahead.s);
                    ahead.s = NULL;
                }
                app_thread_leave();
                return NULL;
            }
            cond_wait_ms(&wake, &lock, 50);
        }
        unsigned my_gen = gen;
        int my_pos = pos;
        cat_track_t t = queue[order[pos]];
        int start = seek_ms > 0 ? seek_ms : 0;
        seek_ms = -1;
        st.track = t;
        st.position_ms = start;
        st.duration_ms = t.duration_ms;
        st.changes++;
        pthread_mutex_unlock(&lock);
        // What was downloaded ahead and isn't this track: dropped.
        if (ahead.s && strcmp(ahead.id, t.id) != 0) {
            stream_close(ahead.s);
            ahead.s = NULL;
        }

        int listened = 0;
        char err[160] = "", started[32];
        utc_now(started, sizeof started);
        outcome_t r = play_one(&t, my_gen, start, &listened, err, sizeof err);
        report(t.id, listened, started);

        pthread_mutex_lock(&lock);
        if (r == FAILED) {
            app_printf("player: %s can't play: %s\n", t.title, err);
            snprintf(st.error, sizeof st.error, "%s: %s", t.title, err);
            failures++;
        } else if (r == ENDED) {
            failures = 0;
        }
        if (r != CHANGED && gen == my_gen && pos == my_pos) {
            // On to the next (or the same, repeating one), or the end.
            int next = r == FAILED && repeat_mode == REPEAT_ONE ? (pos + 1 < qcount ? pos + 1 : -1) : after(pos);
            if (next < 0 || failures >= 5 || (r == FAILED && failures >= qcount)) {
                at_end = 1;
                failures = 0;
                pos = next < 0 ? pos : next;
            } else {
                pos = next;
            }
            gen++;
        }
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}

void player_init(void)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    if (pthread_create(&t, &attr, audio, NULL) != 0)
        app_printf("player: no audio thread\n");
    pthread_attr_destroy(&attr);
}
