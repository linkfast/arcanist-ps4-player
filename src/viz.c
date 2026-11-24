// PRO'VIZ on the PS4: U4 EX and HighPulse as PRO'VIZ's triangle lists (proviz::gs, rust/ps4viz) drawn with the GPU
// (src/gs_run.c over src/gpu.c) into a 1920×1080 picture of the show's own, which the "TV" layout draws full screen.
// Two pictures by turns: the one drawn last frame is the feedback the shows draw with. Listens to what plays (a demo
// signal while nothing does).
#include "viz.h"

#include <stdio.h>
#include <string.h>

#include "clock.h"
#include "gfx.h"
#include "gs_run.h"
#include "log.h"
#include "player.h"
#include "ps4viz.h"
#include "ui.h"

#define WINDOW PS4VIZ_WINDOW
#define SHOW_W 1920
#define SHOW_H 1080

static ps4viz_viz_t *show;
static GsRun run;
static GpuImage pictures[2];
static int current, drawn, failed, show_kind = VIZ_U4EX, stats, scene = -1;
static uint64_t last_us, fps_since;
static int fps_frames, fps;
static char name[128] = "U4 EX", how[200] = "starting";
static char error[300];

void viz_init(void) {}

static void drop_show(void)
{
    if (show)
        ps4viz_viz_free(show);
    show = NULL;
    for (uint32_t i = 0; i < run.target_count; i++)
        gpu_image_free(&run.targets[i]);
    run.target_count = 0;
}

void viz_shutdown(void)
{
    drop_show();
    for (int i = 0; i < 2; i++)
        gpu_image_free(&pictures[i]);
}

static int make_show(void)
{
    drop_show();
    uint32_t kind = show_kind == VIZ_U4EX ? PS4VIZ_SHOW_U4EX : PS4VIZ_SHOW_PULSE;
    show = ps4viz_viz_new(SHOW_W, SHOW_H, 16.0f / 9.0f, 0x2545f491u, kind, scene);
    if (!show) {
        snprintf(error, sizeof error, "PRO'VIZ couldn't start");
        return 0;
    }
    uint32_t n = 0;
    const ps4viz_target_t *t = ps4viz_viz_targets(show, &n);
    if (gs_run_init(&run, t, n) != 0) {
        snprintf(error, sizeof error, "no GPU memory for the show's pictures");
        return 0;
    }
    return 1;
}

void viz_render(void)
{
    if (failed)
        return;
    if (!pictures[0].mem) {
        if (gpu_image_create(&pictures[0], SHOW_W, SHOW_H) != 0 || gpu_image_create(&pictures[1], SHOW_W, SHOW_H) != 0) {
            failed = 1;
            snprintf(error, sizeof error, "no GPU memory for the show");
            return;
        }
    }
    if (!show) {
        uint64_t t0 = clock_us();
        if (!make_show()) {
            failed = 1;
            app_log("viz: %s", error);
            return;
        }
        app_log("viz: %s ready in %u ms", show_kind == VIZ_U4EX ? "U4 EX" : "HighPulse",
                (unsigned)((clock_us() - t0) / 1000));
        last_us = clock_us();
    }
    uint64_t now = clock_us();
    float dt = (float)(now - last_us) / 1e6f;
    last_us = now;
    if (dt > 0.1f)
        dt = 0.1f;
    static float samples[WINDOW];
    int live = player_window(samples, WINDOW);
    ps4viz_viz_listen(show, live ? samples : NULL, live ? WINDOW : 0);
    ps4viz_frame_t frame;
    ps4viz_viz_frame(show, dt, &frame);
    gs_run_frame(&run, &frame, &pictures[current], &pictures[current ^ 1]);
    // The picture is read by the screen's draw next.
    gpu_barrier();
    drawn = current;
    current ^= 1;

    fps_frames++;
    if (now - fps_since >= 1000000) {
        fps = fps_frames;
        fps_frames = 0;
        fps_since = now;
    }
    snprintf(name, sizeof name, "%s%s", show_kind == VIZ_U4EX ? "U4 EX · " : "HighPulse · ", ps4viz_viz_name(show));
    snprintf(how, sizeof how, "%dx%d %d fps · GNM · %u vertices", SHOW_W, SHOW_H, fps, frame.vertex_count);
}

void viz_draw(int w, int h)
{
    if (!show || failed) {
        ui_background_sized(w, h);
        if (failed)
            ui_text_wrapped(60, 80, w - 120, C_ERROR, 1.0f, error);
        return;
    }
    gfx_draw_image(&pictures[drawn], 0, 0, (float)w, (float)h);
    if (stats) {
        ui_rect(30, 30, 760, 74, RGBA8(0, 0, 0, 150));
        ui_text(46, 62, C_TEXT, 1.1f, name);
        ui_text(46, 92, C_MUTED, 0.9f, how);
    }
}

void viz_scene(int dir)
{
    // The gs show takes its scene when it is made: made again for another one (U4 EX has eight).
    if (show_kind != VIZ_U4EX)
        return;
    scene = scene < 0 ? (dir > 0 ? 0 : 7) : (scene + dir + 8) % 8;
    drop_show();
}

void viz_rotate(void)
{
    scene = -1;
    drop_show();
}

void viz_switch(void)
{
    show_kind = show_kind == VIZ_U4EX ? VIZ_HIGHPULSE : VIZ_U4EX;
    drop_show();
}

void viz_toggle_stats(void) { stats = !stats; }

int viz_stats_shown(void) { return stats; }

const char *viz_name(void) { return name; }

const char *viz_how(void) { return how; }
