// The TV (src/tv.c): while signing in, the device's code in big; signed in, PRO'VIZ full screen with what plays over
// it. The GamePad's "PRO'VIZ" screen (tv_remote_loop) is the show's remote control.
#ifndef TV_H
#define TV_H

void tv_init(void);
void tv_shutdown(void);
// The GamePad as the show's remote, until Back.
void tv_remote_loop(void);
// The autotest's "do tv <what>": next, prev, rotate, switch, stats.
void tv_command(const char *what);
void tv_describe(char *out, int size);

#endif
