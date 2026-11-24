// Signed in: the server's library and the player (docs/library.md). A side bar of sections (search, artists, albums,
// songs, playlists, StarTracks, now playing, PRO'VIZ, account), lists that scroll with the buttons or a finger, the now
// playing screen, and the track playing along the bottom.
#ifndef LIBRARY_H
#define LIBRARY_H

typedef enum { LIB_STAY, LIB_OPEN_SHOW, LIB_SIGN_OUT, LIB_SESSION_ENDED } lib_out_t;

// After signing in (or resuming): starts at the albums; `offline` (the server didn't answer): at the downloads.
void library_open(int offline);
// One frame (draws it whole).
lib_out_t library_frame(void);
// Signing out: drops what was loaded.
void library_close(void);
// The autotest's shortcuts: "album <id>", "playlist <id>", "search <words>", "section <n>", "offline <seconds>".
void library_command(const char *cmd, const char *arg);
// What the autotest log says about the library: section, view, rows, focus.
void library_state(char *out, int size);

#endif
