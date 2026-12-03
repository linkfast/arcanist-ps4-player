#include "catalog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../third_party/cjson/cJSON.h"
#include "strings.h"

#define PAGE 100

static void copy(char *dst, size_t size, const char *src)
{
    snprintf(dst, size, "%s", src ? src : "");
}

static const char *str(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

// Numbers come as numbers or as strings (int64 in JSON).
static long long num(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsNumber(v))
        return (long long)v->valuedouble;
    if (cJSON_IsString(v))
        return atoll(v->valuestring);
    return 0;
}

void cat_duration(int ms, char *out, size_t size)
{
    int s = ms / 1000;
    if (s >= 3600)
        snprintf(out, size, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else
        snprintf(out, size, "%d:%02d", s / 60, s % 60);
}

void cat_list_init(cat_list_t *l, list_kind_t kind, const char *id, const char *query)
{
    memset(l, 0, sizeof(*l));
    l->kind = kind;
    copy(l->id, sizeof l->id, id);
    copy(l->query, sizeof l->query, query);
    l->total = -1;
}

void cat_list_free(cat_list_t *l)
{
    free(l->rows);
    free(l->tracks);
    l->rows = NULL;
    l->tracks = NULL;
    l->count = l->cap = l->ntracks = l->tracks_cap = 0;
}

static cat_row_t *add_row(cat_list_t *l, row_kind_t kind)
{
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        cat_row_t *r = realloc(l->rows, (size_t)cap * sizeof *r);
        if (!r)
            return NULL;
        l->rows = r;
        l->cap = cap;
    }
    cat_row_t *r = &l->rows[l->count++];
    memset(r, 0, sizeof(*r));
    r->kind = kind;
    r->track = -1;
    return r;
}

static int add_track(cat_list_t *l, const cat_track_t *t)
{
    if (l->ntracks == l->tracks_cap) {
        int cap = l->tracks_cap ? l->tracks_cap * 2 : 64;
        cat_track_t *n = realloc(l->tracks, (size_t)cap * sizeof *n);
        if (!n)
            return -1;
        l->tracks = n;
        l->tracks_cap = cap;
    }
    l->tracks[l->ntracks] = *t;
    return l->ntracks++;
}

void cat_track_from_json(const void *json, cat_track_t *out)
{
    const cJSON *o = json;
    memset(out, 0, sizeof(*out));
    copy(out->id, sizeof out->id, str(o, "id"));
    copy(out->title, sizeof out->title, str(o, "title"));
    copy(out->art, sizeof out->art, str(o, "artworkId"));
    out->duration_ms = (int)num(o, "durationMs");
    out->number = (int)num(o, "trackNumber");
    out->disc = (int)num(o, "discNumber");
    out->starred = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "starred"));
    const cJSON *album = cJSON_GetObjectItemCaseSensitive(o, "album");
    if (cJSON_IsObject(album)) {
        copy(out->album, sizeof out->album, str(album, "title"));
        copy(out->album_id, sizeof out->album_id, str(album, "id"));
    }
    // The performers (PRIMARY, then FEATURED), not the composers.
    const cJSON *artists = cJSON_GetObjectItemCaseSensitive(o, "artists"), *a;
    for (int pass = 0; pass < 2; pass++) {
        cJSON_ArrayForEach(a, artists)
        {
            const char *role = str(a, "role"), *name = str(a, "name");
            if (!name || !role || strcmp(role, pass ? "FEATURED" : "PRIMARY") != 0)
                continue;
            if (strstr(out->artist, name))
                continue;
            size_t n = strlen(out->artist);
            snprintf(out->artist + n, sizeof out->artist - n, "%s%s", n ? ", " : "", name);
        }
    }
    if (!out->artist[0]) {
        const cJSON *aa = cJSON_GetObjectItemCaseSensitive(o, "albumArtist");
        if (cJSON_IsObject(aa))
            copy(out->artist, sizeof out->artist, str(aa, "name"));
    }
    // The first file: its format says how it can play here (src/player.c).
    const cJSON *files = cJSON_GetObjectItemCaseSensitive(o, "files");
    const cJSON *f = cJSON_IsArray(files) ? cJSON_GetArrayItem(files, 0) : NULL;
    if (f) {
        copy(out->stream, sizeof out->stream, str(f, "streamUrl"));
        copy(out->format, sizeof out->format, str(f, "format"));
        out->sample_rate = (int)num(f, "sampleRate");
        out->size = num(f, "size");
    }
    if (!out->stream[0])
        copy(out->stream, sizeof out->stream, str(o, "streamUrl"));
}

static void track_row(cat_list_t *l, const cJSON *json)
{
    if (!cJSON_IsObject(json))
        return;
    cat_track_t t;
    cat_track_from_json(json, &t);
    int index = add_track(l, &t);
    cat_row_t *r = index >= 0 ? add_row(l, ROW_TRACK) : NULL;
    if (!r)
        return;
    copy(r->id, sizeof r->id, t.id);
    copy(r->title, sizeof r->title, t.title);
    if (t.album[0] && l->kind != LIST_ALBUM_TRACKS)
        snprintf(r->sub, sizeof r->sub, "%.70s  ·  %.70s", t.artist, t.album);
    else
        copy(r->sub, sizeof r->sub, t.artist);
    copy(r->art, sizeof r->art, t.art);
    r->track = index;
}

void cat_list_add_row(cat_list_t *l, const cat_row_t *r)
{
    cat_row_t *n = add_row(l, r->kind);
    if (n)
        *n = *r;
}

void cat_list_add_track(cat_list_t *l, const cat_track_t *t)
{
    int index = add_track(l, t);
    cat_row_t *r = index >= 0 ? add_row(l, ROW_TRACK) : NULL;
    if (!r)
        return;
    copy(r->id, sizeof r->id, t->id);
    copy(r->title, sizeof r->title, t->title);
    if (t->album[0])
        snprintf(r->sub, sizeof r->sub, "%.70s  ·  %.70s", t->artist, t->album);
    else
        copy(r->sub, sizeof r->sub, t->artist);
    copy(r->art, sizeof r->art, t->art);
    r->track = index;
}

int cat_track_fetch(const char *id, cat_track_t *out)
{
    char path[80], err[128];
    snprintf(path, sizeof path, "/tracks/%s", id);
    void *a = NULL;
    if (arc_api("GET", path, NULL, &a, err, sizeof err) != ARC_OK || !a) {
        cJSON_Delete(a);
        return 0;
    }
    cat_track_from_json(a, out);
    cJSON_Delete(a);
    return out->stream[0] != 0;
}

static void album_row(cat_list_t *l, const cJSON *a)
{
    cat_row_t *r = add_row(l, ROW_ALBUM);
    if (!r)
        return;
    copy(r->id, sizeof r->id, str(a, "id"));
    copy(r->title, sizeof r->title, str(a, "title"));
    copy(r->art, sizeof r->art, str(a, "artworkId"));
    const cJSON *artist = cJSON_GetObjectItemCaseSensitive(a, "artist");
    const char *name = cJSON_IsObject(artist) ? str(artist, "name") : NULL;
    long long year = num(a, "year");
    if (name && year > 0)
        snprintf(r->sub, sizeof r->sub, "%s  ·  %lld", name, year);
    else if (name)
        copy(r->sub, sizeof r->sub, name);
    else if (year > 0)
        snprintf(r->sub, sizeof r->sub, "%lld", year);
}

static void artist_row(cat_list_t *l, const cJSON *a)
{
    cat_row_t *r = add_row(l, ROW_ARTIST);
    if (!r)
        return;
    copy(r->id, sizeof r->id, str(a, "id"));
    copy(r->title, sizeof r->title, str(a, "name"));
}

static void playlist_row(cat_list_t *l, const cJSON *p)
{
    cat_row_t *r = add_row(l, ROW_PLAYLIST);
    if (!r)
        return;
    copy(r->id, sizeof r->id, str(p, "id"));
    copy(r->title, sizeof r->title, str(p, "name"));
    snprintf(r->sub, sizeof r->sub, T(T_N_TRACKS), (int)num(p, "trackCount"));
    const cJSON *arts = cJSON_GetObjectItemCaseSensitive(p, "artworkIds");
    const cJSON *first = cJSON_IsArray(arts) ? cJSON_GetArrayItem(arts, 0) : NULL;
    if (cJSON_IsString(first))
        copy(r->art, sizeof r->art, first->valuestring);
}

static void header_row(cat_list_t *l, text_t title)
{
    cat_row_t *r = add_row(l, ROW_HEADER);
    if (r)
        copy(r->title, sizeof r->title, T(title));
}

arc_result_t cat_list_load(const cat_list_t *l, cat_list_t *page, char *err, size_t errlen)
{
    cat_list_init(page, l->kind, l->id, l->query);
    char path[600], after[260] = "";
    if (l->next[0]) {
        char e[240];
        arc_escape(l->next, e, sizeof e);
        snprintf(after, sizeof after, "&after=%s", e);
    }
    switch (l->kind) {
    case LIST_ARTISTS:
        snprintf(path, sizeof path, "/artists?first=%d%s", PAGE, after);
        break;
    case LIST_ALBUMS:
        if (l->id[0])
            snprintf(path, sizeof path, "/albums?artistId=%s&first=%d%s", l->id, PAGE, after);
        else
            snprintf(path, sizeof path, "/albums?first=%d%s", PAGE, after);
        break;
    case LIST_TRACKS:
        snprintf(path, sizeof path, "/tracks?first=%d%s", PAGE, after);
        break;
    case LIST_ALBUM_TRACKS:
        snprintf(path, sizeof path, "/tracks?albumId=%s&first=500%s", l->id, after);
        break;
    case LIST_PLAYLISTS:
        snprintf(path, sizeof path, "/playlists");
        break;
    case LIST_PLAYLIST:
        snprintf(path, sizeof path, "/playlists/%s/entries?first=200%s", l->id, after);
        break;
    case LIST_STARRED:
        snprintf(path, sizeof path, "/me/star-tracks?first=%d%s", PAGE, after);
        break;
    case LIST_SEARCH: {
        char q[400];
        arc_escape(l->query, q, sizeof q);
        snprintf(path, sizeof path, "/search?query=%s&first=20", q);
        break;
    }
    case LIST_OFFLINE:
    case LIST_OFFLINE_TRACKS:
        // Made from the card (src/offline.c), never asked of the server.
        page->loaded = 1;
        return ARC_OK;
    }
    void *answer = NULL;
    arc_result_t r = arc_api("GET", path, NULL, &answer, err, errlen);
    cJSON *a = answer;
    if (r != ARC_OK) {
        cJSON_Delete(a);
        return r;
    }
    page->loaded = 1;
    const cJSON *items = cJSON_IsArray(a) ? a : cJSON_GetObjectItemCaseSensitive(a, "items"), *it;
    switch (l->kind) {
    case LIST_ARTISTS:
        cJSON_ArrayForEach(it, items) artist_row(page, it);
        break;
    case LIST_ALBUMS:
        cJSON_ArrayForEach(it, items) album_row(page, it);
        break;
    case LIST_TRACKS:
    case LIST_ALBUM_TRACKS:
        cJSON_ArrayForEach(it, items) track_row(page, it);
        break;
    case LIST_PLAYLISTS:
        cJSON_ArrayForEach(it, items) playlist_row(page, it);
        break;
    case LIST_PLAYLIST:
    case LIST_STARRED:
        {
            int before = page->ntracks;
            cJSON_ArrayForEach(it, items) track_row(page, cJSON_GetObjectItemCaseSensitive(it, "track"));
            if (l->kind == LIST_STARRED)
                for (int i = before; i < page->ntracks; i++)
                    page->tracks[i].starred = 1;
        }
        break;
    case LIST_OFFLINE:
    case LIST_OFFLINE_TRACKS:
        break;
    case LIST_SEARCH: {
        static const struct {
            const char *key;
            text_t title;
            void (*row)(cat_list_t *, const cJSON *);
        } parts[] = {
            { "tracks", T_SONGS, track_row },
            { "albums", T_ALBUMS, album_row },
            { "artists", T_ARTISTS, artist_row },
            { "playlists", T_PLAYLISTS, playlist_row },
        };
        for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
            const cJSON *list = cJSON_GetObjectItemCaseSensitive(a, parts[i].key);
            if (!cJSON_GetArraySize(list))
                continue;
            header_row(page, parts[i].title);
            cJSON_ArrayForEach(it, list) parts[i].row(page, it);
        }
        break;
    }
    }
    if (!cJSON_IsArray(a)) {
        copy(page->next, sizeof page->next, str(a, "nextCursor"));
        const cJSON *total = cJSON_GetObjectItemCaseSensitive(a, "totalCount");
        page->total = total ? (int)num(a, "totalCount") : -1;
    }
    cJSON_Delete(a);
    return ARC_OK;
}

void cat_list_join(cat_list_t *l, cat_list_t *page)
{
    int base = l->ntracks;
    for (int i = 0; i < page->ntracks; i++)
        add_track(l, &page->tracks[i]);
    for (int i = 0; i < page->count; i++) {
        cat_row_t *r = add_row(l, page->rows[i].kind);
        if (!r)
            break;
        *r = page->rows[i];
        if (r->track >= 0)
            r->track += base;
    }
    memcpy(l->next, page->next, sizeof l->next);
    if (page->total >= 0)
        l->total = page->total;
    l->loaded = 1;
    cat_list_free(page);
}
