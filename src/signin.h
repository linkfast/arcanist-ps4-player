// Connecting to an Arcanist and signing in (docs/sign-in.md), then the home screen while signed in.
// The default way in is the device's code, as a QR code and as text to type in a browser; user and password are a
// button away, with a second step by code only (authenticator app or recovery code).
#ifndef SIGNIN_H
#define SIGNIN_H

typedef enum { SIGNIN_STAY, SIGNIN_OPEN_SHOW, SIGNIN_HOME } signin_out_t;

// After vita2d, the network and ui_init. Resumes the saved session, if any.
void signin_init(void);
// One frame of the current screen (draws it whole). Signed in, SIGNIN_HOME without drawing: the library's turn
// (src/library.c; arc_auth_set has the session).
signin_out_t signin_frame(void);
// True once each time signing in finished (the library starts over).
int signin_entered_home(void);
// The library started without the server (it didn't answer, and there is music on the card).
int signin_offline(void);
// Signs out (the server forgets the session), back to signing in.
void signin_sign_out(void);
// The session stopped working (the server said so): sign in again.
void signin_session_ended(void);
// Signed in: the library shows.
int signin_is_home(void);
// One line on where the sign-in stands (the autotest's log).
void signin_describe(char *out, int size);
// The TV while signing in (src/tv.c), in its w x h layout.
void signin_tv(int w, int h);
// The autotest's "do server <address>".
void signin_command(const char *cmd, const char *arg);
#ifdef SIGNIN_TOUR
// Shows tour step `step` (made-up data, no network); false past the last.
int signin_tour(int step);
// What tour step `step` presses (in its frame `press`) or touches.
// Where the tour stands (screen, address, server, code, camera, message), one line.
void signin_tour_state(char *out, int size);
void signin_tour_input(int step, int press, unsigned *buttons, int *touch, int *x, int *y);
#endif

#endif
