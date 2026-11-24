// The PS4's own keyboard (sceImeDialog, a system overlay over the app) behind ui.h's ime_open / ime_poll. The app keeps
// drawing frames while it is up and gets no input meanwhile.
#ifndef IME_H
#define IME_H

#include "gfx.h"

// The keyboard is up: the app gets no input meanwhile.
int ime_running(void);
// The system draws it: nothing to draw here (kept for the screens' code).
void ime_draw(gfx_screen_t screen);
void ime_shutdown(void);

#endif
