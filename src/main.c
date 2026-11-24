// Arcanist Player for PS4: signing in to an Arcanist (src/signin.c), its library and the player (src/library.c,
// src/player.c), and PRO'VIZ full screen listening to what plays (src/tv.c, src/viz.c). The screens' code is the Wii U
// player's (itself the Vita's), laid out in 960×544 and scaled onto the 1080p screen (src/ui.c, src/gfx.c), drawn
// with the GPU through GNM (src/gpu.c).
#include <orbis/libkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "artwork.h"
#include "audio_out.h"
#include "autotest.h"
#include "gfx.h"
#include "gpu.h"
#include "ime.h"
#include "library.h"
#include "log.h"
#include "net.h"
#include "offline.h"
#include "player.h"
#include "ps4viz.h"
#include "signin.h"
#include "strings.h"
#include "tv.h"
#include "ui.h"
#include "video.h"

#define APP_NAME "Arcanist Player for PS4"
#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif

int sceSystemServiceHideSplashScreen(void);
int sceSystemServiceLoadExec(const char *path, char *const argv[]);

static int running = 1;
// The autotest's "do show": the show full screen from the main loop (not from inside the script's step).
static int want_show;

// The PS4 closes apps itself (from the home screen): the loop runs until then, or until the app asks to leave.
int app_running(void) { return running; }

void app_exit(void)
{
    running = 0;
    sceSystemServiceLoadExec("exit", NULL);
}

static void hang(const char *why)
{
    app_log("%s: %s", APP_NAME, why);
    for (;;)
        sceKernelUsleep(1000000);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    app_log_open();
    app_watchdog_start();
    app_log("%s %s: started", APP_NAME, APP_VERSION);
    Ps4vizSelfTest t;
    ps4viz_self_test(&t);
    app_log("selftest: frames %u beats %u period %.4f bass %.4f mid %.4f treble %.4f level %.4f energy %.4f spectrum %.1f "
            "analysis %u us (worst %u us)",
            t.frames, t.beats, t.period, t.bass, t.mid, t.treble, t.level, t.energy, t.spectrum, t.analysis_us,
            t.worst_frame_us);
    strings_init();
    static Video video;
    if (video_open(&video) != 0 || gpu_init(&video) != 0)
        hang("no screen");
    if (!gfx_init())
        hang(gfx_error());
    sceSystemServiceHideSplashScreen();
    ui_init();
    if (!net_init())
        app_log("%s: no network", APP_NAME);
    autotest_init();
    art_init();
    offline_init();
    audio_out_open();
    player_init();
    tv_init();
    signin_init();
    while (app_running()) {
        if (signin_frame() != SIGNIN_HOME)
            continue;
        if (signin_entered_home())
            library_open(signin_offline());
        if (want_show) {
            want_show = 0;
            tv_remote_loop();
            continue;
        }
        switch (library_frame()) {
        case LIB_OPEN_SHOW:
            tv_remote_loop();
            break;
        case LIB_SIGN_OUT:
            signin_sign_out();
            break;
        case LIB_SESSION_ENDED:
            signin_session_ended();
            break;
        default:
            break;
        }
    }
    app_log("%s: closing", APP_NAME);
    player_stop();
    app_threads_end(3000);
    ime_shutdown();
    audio_out_close();
    app_log_close();
    return 0;
}

void autotest_command(const char *cmd, const char *arg)
{
    if (!strcmp(cmd, "tv")) {
        tv_command(arg);
    } else if (!strcmp(cmd, "show")) {
        // The show full screen (as the library's PRO'VIZ button), until back.
        want_show = 1;
    } else if (signin_is_home())
        library_command(cmd, arg);
    else
        signin_command(cmd, arg);
}

void autotest_describe(char *out, int size)
{
    char tv[200];
    tv_describe(tv, sizeof tv);
    char screen[700];
    if (signin_is_home())
        library_state(screen, sizeof screen);
    else
        signin_describe(screen, sizeof screen);
    snprintf(out, (size_t)size, "%s | tv: %s", screen, tv);
}
