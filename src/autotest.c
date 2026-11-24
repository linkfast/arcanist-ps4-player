#include "autotest.h"

void app_exit(void);
#include "clock.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "ui.h"

#define DIR APP_DIR
#define MAX_LINES 400

static char *lines[MAX_LINES];
static int count, at;
static int active;
// The step running: until when, and how far into it (frames).
static uint64_t until;
static int frame_in_step;
static int traced;

int autotest_init(void)
{
    FILE *f = fopen(DIR "/autotest.txt", "rb");
    if (!f)
        return 0;
    char line[256];
    while (count < MAX_LINES && fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' '))
            line[--n] = 0;
        if (!n || line[0] == '#')
            continue;
        lines[count++] = strdup(line);
    }
    fclose(f);
    remove(DIR "/autotest.log");
    remove(DIR "/trace.log");
    active = count > 0;
    traced = active;
    app_printf("autotest: %d steps\n", count);
    return active;
}

int autotest_active(void)
{
    return traced;
}

void autotest_trace(const char *fmt, ...)
{
    if (!traced)
        return;
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    FILE *f = fopen(DIR "/trace.log", "ab");
    if (f) {
        fprintf(f, "%llu %s\n", (unsigned long long)(clock_us() / 1000), line);
        fclose(f);
    }
}

static unsigned button(const char *name)
{
    static const struct {
        const char *name;
        unsigned b;
    } map[] = {
        { "up", BTN_UP }, { "down", BTN_DOWN }, { "left", BTN_LEFT }, { "right", BTN_RIGHT },
        { "a", BTN_A }, { "b", BTN_B }, { "x", BTN_X }, { "y", BTN_Y },
        { "l", BTN_L }, { "r", BTN_R }, { "zl", BTN_ZL }, { "zr", BTN_ZR },
        { "plus", BTN_PLUS }, { "minus", BTN_MINUS },
        // The Vita scripts' names, where the PS4 has the same role: confirm, back, the face buttons, START, SELECT.
        { "cross", BTN_A }, { "circle", BTN_B }, { "square", BTN_Y }, { "triangle", BTN_X },
        { "start", BTN_PLUS }, { "select", BTN_MINUS },
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (!strcmp(name, map[i].name))
            return map[i].b;
    return 0;
}

static void write_log(const char *label)
{
    char state[900];
    autotest_describe(state, sizeof state);
    FILE *f = fopen(DIR "/autotest.log", "ab");
    if (f) {
        fprintf(f, "%s: %s\n", label, state);
        fclose(f);
    }
    app_printf("autotest %s: %s\n", label, state);
}

static void next_step(void)
{
    at++;
    frame_in_step = 0;
    until = 0;
    ui_script(0, 0, 0, 0);
}

void autotest_step(void)
{
    if (!active)
        return;
    if (at >= count) {
        ui_script(0, 0, 0, 0);
        active = 0;
        return;
    }
    char cmd[32] = "", a[64] = "";
    int x = 0, y = 0, z = 0;
    sscanf(lines[at], "%31s", cmd);
    uint64_t now = clock_us();
    int f = frame_in_step++;
    if (!strcmp(cmd, "wait")) {
        float s = 0;
        sscanf(lines[at], "%*s %f", &s);
        if (!until)
            until = now + (uint64_t)(s * 1e6f);
        if (now >= until)
            next_step();
    } else if (!strcmp(cmd, "press")) {
        sscanf(lines[at], "%*s %63s", a);
        // Held two frames, then let go for two.
        ui_script(f < 2 ? button(a) : 0, 0, 0, 0);
        if (f >= 3)
            next_step();
    } else if (!strcmp(cmd, "tap")) {
        sscanf(lines[at], "%*s %d %d", &x, &y);
        ui_script(0, f < 3, x, y);
        if (f >= 5)
            next_step();
    } else if (!strcmp(cmd, "drag")) {
        sscanf(lines[at], "%*s %d %d %d", &x, &y, &z);
        int steps = 20;
        if (f <= steps)
            ui_script(0, 1, x, y + (z - y) * f / steps);
        else
            ui_script(0, 0, 0, 0);
        if (f >= steps + 2)
            next_step();
    } else if (!strcmp(cmd, "waitfor")) {
        // waitfor <seconds> <text>: until what the app says it shows contains the text, or the time is up.
        float s = 0;
        int skip = 0;
        sscanf(lines[at], "%*s %f %n", &s, &skip);
        if (!until)
            until = now + (uint64_t)(s * 1e6f);
        char state[900];
        if (f % 30 == 0) {
            autotest_describe(state, sizeof state);
            if ((skip && strstr(state, lines[at] + skip)) || now >= until)
                next_step();
        }
    } else if (!strcmp(cmd, "log")) {
        write_log(lines[at] + 4);
        next_step();
    } else if (!strcmp(cmd, "mark")) {
        char path[128];
        if (f == 0) {
            snprintf(path, sizeof path, DIR "/ack-%s", lines[at] + 5);
            remove(path);
            snprintf(path, sizeof path, DIR "/mark-%s", lines[at] + 5);
            FILE *m = fopen(path, "wb");
            if (m)
                fclose(m);
            until = now + 20000000ull;
        }
        FILE *ack = NULL;
        if (f % 10 == 9) {
            snprintf(path, sizeof path, DIR "/ack-%s", lines[at] + 5);
            ack = fopen(path, "rb");
            if (ack)
                fclose(ack);
        }
        if (ack || now >= until)
            next_step();
    } else if (!strcmp(cmd, "do")) {
        char c[32] = "";
        int skip = 0;
        sscanf(lines[at], "%*s %31s %n", c, &skip);
        autotest_command(c, skip ? lines[at] + skip : "");
        next_step();
    } else if (!strcmp(cmd, "quit")) {
        write_log("quit");
        app_exit();
        active = 0;
    } else {
        app_printf("autotest: what is \"%s\"?\n", lines[at]);
        next_step();
    }
}
