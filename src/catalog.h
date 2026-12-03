// The server's library as the screens list it (REST /rest/v1, docs/library.md): pages of artists, albums, tracks,
// playlists, StarTracks and search results, read into rows. Loading blocks (HTTP): run it from a job (src/job.h).
#ifndef CATALOG_H
#define CATALOG_H
#include <stddef.h>

#include "arcanist.h"

// A track as the player needs it: what to show, and the file to stream.
typedef struct {
    char id[40];
    char title[128];
    char artist[128];
    char album[128];
    char album_id[40];
    char art[40];          // artworkId ("" for none)
    int duration_ms;
    int number, disc;      // on its album (0: unknown)
    char stream[256];      // the file's streamUrl (signed, relative to the server)
    char format[12];       // "FLAC", "MP3"… as the server names it
    int sample_rate;
    long long size;
    int starred;           // in the account's StarTracks
} cat_track_t;

typedef enum { ROW_ARTIST, ROW_ALBUM, ROW_TRACK, ROW_PLAYLIST, ROW_HEADER } row_kind_t;

typedef struct {
    row_kind_t kind;
    char id[40];
    char title[128];
    char sub[160];
    char art[40];
    int track; // ROW_TRACK: its index in the list's tracks
} cat_row_t;

// What a list shows.
typedef enum {
    LIST_ARTISTS,        // all of them
    LIST_ALBUMS,         // all, or an artist's (`id`)
    LIST_TRACKS,         // all
    LIST_ALBUM_TRACKS,   // an album's (`id`), in order
    LIST_PLAYLISTS,
    LIST_PLAYLIST,       // a playlist's entries (`id`)
    LIST_STARRED,
    LIST_SEARCH,         // `query`: artists, albums, tracks, playlists
    LIST_OFFLINE,        // the Downloads section (src/offline.c, nothing asked of the server)
    LIST_OFFLINE_TRACKS, // a downloaded collection's songs (`id`; "*": all)
} list_kind_t;

typedef struct {
    list_kind_t kind;
    char id[40];
    char query[128];
    cat_row_t *rows;
    int count, cap;
    cat_track_t *tracks;
    int ntracks, tracks_cap;
    char next[200]; // the next page's cursor; "" when all is loaded
    int total;      // as the server counts them (-1 unknown)
    int loaded;     // a page came back (even empty)
} cat_list_t;

void cat_list_init(cat_list_t *l, list_kind_t kind, const char *id, const char *query);
void cat_list_free(cat_list_t *l);
// The next page (the first, when nothing is loaded yet) into a separate list, then joined with cat_list_join (on the
// drawing loop's side): loading never touches what is shown.
arc_result_t cat_list_load(const cat_list_t *l, cat_list_t *page, char *err, size_t errlen);
void cat_list_join(cat_list_t *l, cat_list_t *page);

// Rows made elsewhere (the Downloads section): a row as it is, a track with its row.
void cat_list_add_row(cat_list_t *l, const cat_row_t *r);
void cat_list_add_track(cat_list_t *l, const cat_track_t *t);
// One track read again (GET tracks/{id}): a fresh streamUrl. False when it can't be.
int cat_track_fetch(const char *id, cat_track_t *out);

// "3:07".
void cat_duration(int ms, char *out, size_t size);

// Reads a track out of the server's JSON (a cJSON object), for the player and the tests.
void cat_track_from_json(const void *json, cat_track_t *out);

#endif
