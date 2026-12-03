// The music player: a queue of the server's tracks, played on a thread of its own through the Vita's audio output.
// FLAC and MP3 files (up to 48 kHz) are played as they are, any other kind is asked of the server converted to MP3
// (docs/library.md). The next track downloads while this one plays. Plays are reported to the server.
// Every call is for the drawing loop's thread and returns at once.
#ifndef PLAYER_H
#define PLAYER_H

#include "catalog.h"

typedef enum { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE } repeat_t;

typedef struct {
    int has;            // something in the queue
    int playing;        // playing (not paused, not stopped at the end)
    int buffering;      // waiting for the network
    int position_ms, duration_ms;
    int index, count;   // where in the queue (in the order it plays)
    cat_track_t track;  // the one playing (or paused)
    int shuffle;
    repeat_t repeat;
    int converted;      // the server converts it to MP3 (not the original file)
    int local;          // played from the memory card (downloaded)
    const char *format; // the file's kind as people know it: "FLAC", "MP3", "AAC"…
    char error[160];    // why the last track couldn't play ("" when it could)
    unsigned changes;   // goes up each time another track starts
} player_state_t;

void player_init(void);
// Replaces the queue with `count` tracks and plays from `start` (-1: anywhere, shuffled). `shuffle` on or off.
void player_play(const cat_track_t *tracks, int count, int start, int shuffle);
// Adds tracks after the one playing, or at the end of the queue.
void player_add(const cat_track_t *tracks, int count, int next);
void player_toggle(void);
void player_next(void);
// The previous track, or back to the start of this one past its first seconds.
void player_prev(void);
// Plays the queue's entry `index` (in play order).
void player_jump(int index);
void player_seek(int ms);
// Forward (or back, negative) from where it is, or from a seek still to be done.
void player_seek_by(int ms);
void player_set_shuffle(int on);
void player_cycle_repeat(void);
// Stops and empties the queue (signing out).
void player_stop(void);
// Stars or unstars a track: at once in the queue, then on the server (put back if it says no).
void player_star(const char *track_id, int starred);
void player_get(player_state_t *out);
// The queue in play order: copies entries from..from+n-1 into out; returns how many.
int player_queue(int from, int n, cat_track_t *out);
// Offline: only downloaded songs play (the others are skipped at once); plays wait to be reported.
void player_set_offline(int offline);
// Sends the plays heard offline (ux0:data/arcanist/plays.json), once the server answers again.
void player_send_saved_plays(void);
// How a track is fetched: as it is (FLAC/MP3 up to 48 kHz and 32 MB) or converted; the server's address for it.
int player_plays_as_is(const cat_track_t *t);
void player_server_url(const cat_track_t *t, int converted, int offset_ms, char *out, size_t size);
// A file kind as the server names it ("MPEG"), as people know it ("MP3").
const char *player_format_name(const char *format);
// The last `n` samples heard (mono, oldest first) for the visualizer; 0 when nothing plays.
int player_window(float *out, int n);

#endif
