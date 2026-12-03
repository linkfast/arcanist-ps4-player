// PRO'VIZ on the PS4: U4 EX in full and HighPulse, PRO'VIZ's own programs on the GPU (proviz's GNM backend, compiled ahead
// with Mesa's RADV: tools/gnm-compile.sh), drawn into the frame's command buffer before the screen's and shown full screen
// by the "TV" layout. Should the full show fail to start, the shows as PRO'VIZ's triangle lists (proviz::gs, src/gs_run.c)
// take its place. Listens to what plays (a demo signal while nothing does).
#include "viz.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "artwork.h"
#include "clock.h"
#include "gfx.h"
#include "gs_run.h"
#include "log.h"
#include "player.h"
#include "ps4viz.h"
#include "ui.h"

typedef struct Ps4Show Ps4Show;
Ps4Show *proviz_ps4_new(uint32_t seed, int32_t scene, int32_t mood, int32_t quality);
const char *proviz_ps4_error(void);
int32_t proviz_ps4_frame(Ps4Show *show, const float *samples, uint32_t count, float dt);
int32_t proviz_ps4_picture(const Ps4Show *show, void **mem, uint32_t *w, uint32_t *h, uint32_t *pitch);
void proviz_ps4_scene(Ps4Show *show, int32_t dir);
void proviz_ps4_rotate(Ps4Show *show);
const char *proviz_ps4_describe(Ps4Show *show);
void proviz_ps4_set_show(Ps4Show *show, int32_t which);
void proviz_ps4_set_cover(Ps4Show *show, const uint8_t *rgba, uint32_t w, uint32_t h);

#define WINDOW PS4VIZ_WINDOW

static Ps4Show *full;
static int full_failed, show_kind = VIZ_U4EX, stats;
static uint64_t last_us;
static char name[128] = "U4 EX", how[200] = "starting";
static char error[300];

// ── The fallback: PRO'VIZ's triangle lists ────────────────────────────────────────────────────────────────────────

#define GS_W 1920
#define GS_H 1080
static ps4viz_viz_t *gs;
static GsRun run;
static GpuImage gs_pictures[2];
static int gs_current, gs_drawn, gs_scene = -1, gs_failed;

static void gs_drop(void)
{
    if (gs)
        ps4viz_viz_free(gs);
    gs = NULL;
    for (uint32_t i = 0; i < run.target_count; i++)
        gpu_image_free(&run.targets[i]);
    run.target_count = 0;
}

static void gs_render(float dt, const float *samples, int live)
{
    if (gs_failed)
        return;
    if (!gs_pictures[0].mem &&
        (gpu_image_create(&gs_pictures[0], GS_W, GS_H) != 0 || gpu_image_create(&gs_pictures[1], GS_W, GS_H) != 0)) {
        gs_failed = 1;
        return;
    }
    if (!gs) {
        uint32_t kind = show_kind == VIZ_U4EX ? PS4VIZ_SHOW_U4EX : PS4VIZ_SHOW_PULSE;
        gs = ps4viz_viz_new(GS_W, GS_H, 16.0f / 9.0f, 0x2545f491u, kind, gs_scene);
        uint32_t n = 0;
        const ps4viz_target_t *t = ps4viz_viz_targets(gs, &n);
        if (!gs || gs_run_init(&run, t, n) != 0) {
            gs_failed = 1;
            return;
        }
    }
    ps4viz_viz_listen(gs, live ? samples : NULL, live ? WINDOW : 0);
    ps4viz_frame_t frame;
    ps4viz_viz_frame(gs, dt, &frame);
    gs_run_frame(&run, &frame, &gs_pictures[gs_current], &gs_pictures[gs_current ^ 1]);
    gpu_barrier();
    gs_drawn = gs_current;
    gs_current ^= 1;
    snprintf(name, sizeof name, "%s%s (triangle lists)", show_kind == VIZ_U4EX ? "U4 EX · " : "HighPulse · ", ps4viz_viz_name(gs));
}

// ── The full show ─────────────────────────────────────────────────────────────────────────────────────────────────

void viz_init(void) {}

void viz_shutdown(void) {}

// The playing album's cover, handed to the show once it has come (U4 EX's Cover puzzle paints with it).
static void send_cover(void)
{
    static char sent[40] = "-";
    player_state_t s;
    player_get(&s);
    const char *id = s.has ? s.track.art : "";
    if (!strcmp(id, sent))
        return;
    if (!id[0]) {
        proviz_ps4_set_cover(full, NULL, 0, 0);
        snprintf(sent, sizeof sent, "%s", id);
        return;
    }
    gfx_texture *t = art_get(id, 256);
    if (!t)
        return;
    int w = gfx_texture_width(t), h = gfx_texture_height(t), pitch;
    const uint32_t *px = gfx_texture_pixels(t, &pitch);
    uint8_t *rgba = malloc((size_t)w * (size_t)h * 4);
    if (!rgba)
        return;
    for (int y = 0; y < h; y++)
        memcpy(rgba + (size_t)y * (size_t)w * 4, px + (size_t)y * (size_t)pitch, (size_t)w * 4);
    proviz_ps4_set_cover(full, rgba, (uint32_t)w, (uint32_t)h);
    free(rgba);
    snprintf(sent, sizeof sent, "%s", id);
}

void viz_render(void)
{
    uint64_t now = clock_us();
    float dt = last_us ? (float)(now - last_us) / 1e6f : 1.0f / 60;
    last_us = now;
    if (dt > 0.1f)
        dt = 0.1f;
    static float samples[WINDOW];
    int live = player_window(samples, WINDOW);
    if (!full && !full_failed) {
        uint64_t t0 = clock_us();
        full = proviz_ps4_new(0x2545f491u, -1, 0, 0);
        if (!full) {
            full_failed = 1;
            snprintf(error, sizeof error, "%s", proviz_ps4_error());
            app_log("viz: the full show can't be drawn (%s): triangle lists instead", error);
        } else {
            app_log("viz: U4 EX in full ready in %u ms", (unsigned)((clock_us() - t0) / 1000));
            if (show_kind == VIZ_HIGHPULSE)
                proviz_ps4_set_show(full, 1);
        }
    }
    if (full_failed) {
        gs_render(dt, samples, live);
        snprintf(how, sizeof how, "%dx%d · GNM · triangle lists", GS_W, GS_H);
        return;
    }
    app_stage = "proviz";
    if (proviz_ps4_frame(full, live ? samples : NULL, live ? WINDOW : 0, dt) != 0) {
        snprintf(error, sizeof error, "%s", proviz_ps4_error());
        app_log("viz: frame failed: %s", error);
    }
    // The pipeline as the app's own drawing wants it, after PRO'VIZ's.
    gfx_restore();
    send_cover();
    const char *d = proviz_ps4_describe(full);
    const char *bar = strchr(d, '|');
    if (bar) {
        snprintf(name, sizeof name, "%s%.*s", show_kind == VIZ_U4EX ? "U4 EX · " : "", (int)(bar - d), d);
        snprintf(how, sizeof how, "%s", bar + 1);
    }
}

void viz_draw(int w, int h)
{
    if (full_failed) {
        if (gs && !gs_failed) {
            gfx_draw_image(&gs_pictures[gs_drawn], 0, 0, (float)w, (float)h, 0);
        } else {
            ui_background_sized(w, h);
            ui_text_wrapped(60, 80, w - 120, C_ERROR, 1.0f, error);
            return;
        }
    } else {
        GpuImage pic;
        memset(&pic, 0, sizeof pic);
        if (!full || proviz_ps4_picture(full, &pic.mem, &pic.width, &pic.height, &pic.pitch) != 0) {
            ui_background_sized(w, h);
            return;
        }
        // The show's picture lies as OpenGL keeps it: rows from the bottom.
        gfx_draw_image(&pic, 0, 0, (float)w, (float)h, 1);
    }
    if (stats) {
        ui_rect(30, 130, 820, 74, RGBA8(0, 0, 0, 150));
        ui_text(46, 162, C_TEXT, 1.1f, name);
        ui_text(46, 192, C_MUTED, 0.9f, how);
    }
}

void viz_scene(int dir)
{
    if (full) {
        proviz_ps4_scene(full, dir);
        return;
    }
    if (show_kind != VIZ_U4EX)
        return;
    gs_scene = gs_scene < 0 ? (dir > 0 ? 0 : 7) : (gs_scene + dir + 8) % 8;
    gs_drop();
}

void viz_rotate(void)
{
    if (full) {
        proviz_ps4_rotate(full);
        return;
    }
    gs_scene = -1;
    gs_drop();
}

void viz_switch(void)
{
    show_kind = show_kind == VIZ_U4EX ? VIZ_HIGHPULSE : VIZ_U4EX;
    if (full)
        proviz_ps4_set_show(full, show_kind == VIZ_HIGHPULSE);
    else
        gs_drop();
}

void viz_toggle_stats(void) { stats = !stats; }

int viz_stats_shown(void) { return stats; }

const char *viz_name(void) { return name; }

const char *viz_how(void) { return how; }
