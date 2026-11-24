// Scripted input for testing the real app in shadPS4 or on a console (tools/autotest.ps1): when /data/arcanist/autotest.txt exists,
// its commands are played as made-up input, one step at a time, on top of the real input:
//   wait <seconds>            nothing for a while
//   waitfor <seconds> <text>  until what the app says it shows (autotest_describe) contains the text, at most that long
//   press <button>            up down left right a b x y l r zl zr plus minus (or the Vita names)
//   tap <x> <y>               a finger down and up (in the 960x544 layout)
//   drag <x> <y0> <y1>        a finger moving from y0 to y1, then lifted
//   log <label>               "<label>: <what the app says it shows>" into /data/arcanist/autotest.log
//   mark <name>               creates /data/arcanist/mark-<name> and waits (up to 20 s) for ack-<name>: the PC
//                             captures the window meanwhile
//   do <command> <argument>   a shortcut into the app (main.c: autotest_command), e.g. "do album <id>"
//   quit                      ends the app
// Nothing happens without the file: a console never has one unless someone puts it there.
#ifndef AUTOTEST_H
#define AUTOTEST_H

// Reads the script; false when there is none.
int autotest_init(void);
// A script runs: the app may write more about itself (autotest_trace).
int autotest_active(void);
// One line into /data/arcanist/trace.log while a script runs (written at once: survives a crash).
void autotest_trace(const char *fmt, ...);
// Once a frame, before ui_input reads the pad (ui.c calls it).
void autotest_step(void);
// What the app shows, one line (main.c: the sign-in's or the library's).
void autotest_describe(char *out, int size);
// A "do" line (main.c).
void autotest_command(const char *cmd, const char *arg);

#endif
