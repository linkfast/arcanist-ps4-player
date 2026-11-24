// Music kept on the memory card for playing without the server (docs/offline.md): albums, playlists and StarTracks
// downloaded with their covers into the SD card (wiiu/arcanist/offline), an index of what is there (index.json), and a thread
// that downloads what was asked, one song at a time. Every call is quick (the index is in memory) and thread-safe.
#ifndef OFFLINE_H
#define OFFLINE_H
#include <stddef.h>

#include "catalog.h"

void offline_init(void);

// A song on the card: its file and how it decodes (FLAC, or MP3). False when it isn't downloaded.
int offline_track_file(const char *track_id, char *path, size_t size, int *flac);
int offline_has(const char *track_id);
// A cover on the card (at that size), or false.
int offline_art_file(const char *art_id, int size, char *path, size_t size_of_path);

// Downloads a collection ("album", "playlist", "starred"): what it is and its songs. Asked again, it is replaced (songs
// gone from it are dropped when no other collection has them).
void offline_download(const char *kind, const char *id, const char *title, const char *sub, const char *art,
                      const cat_track_t *tracks, int count);
// Removes a collection and the songs only it had.
void offline_remove(const char *id);
// A collection: 0 not downloaded, 1 downloading (done of total so far), 2 all here; failed: songs that couldn't be.
int offline_state(const char *id, int *done, int *total, int *failed);

// The Downloads section: one row per collection (ROW_ALBUM / ROW_PLAYLIST; the first, id "*", every song).
void offline_list(cat_list_t *out);
// A collection's songs ("*": every one), as tracks to play.
void offline_list_tracks(const char *id, cat_list_t *out);
// Songs on the card and their bytes.
int offline_count(long long *bytes);
// Goes up whenever the index or the downloads change (the screens rebuild what they show).
unsigned offline_version(void);
// What downloads now: its title, and how many wait (0: nothing). *card_full when it stopped for lack of room.
int offline_activity(char *title, size_t size, int *card_full);

#endif
