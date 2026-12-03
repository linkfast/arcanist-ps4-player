#include "tv.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gfx.h"
#include "ime.h"
#include "log.h"
#include "player.h"
#include "signin.h"
#include "strings.h"
#include "ui.h"
#include "viz.h"

int app_running(void);

// The bar over the show, laid out as the Symbian player's: what plays, previous / play / next, back at the top left and
// the StarTrack at the top right. Shown for a while after a button or another song, then the show alone.
#define HUD_SECONDS 6.0f
#define BAR_H 196
#define CELL 140

static unsigned seen_changes;
static float hud_until;

void tv_init(void)
{
    viz_init();
}

void tv_shutdown(void)
{
    viz_shutdown();
}

static void hud_show(void) { hud_until = ui_time() + HUD_SECONDS; }

static void text_fit(int x, int baseline, uint32_t color, float scale, const char *text, int max_w)
{
    if (ui_text_width(scale, text) <= max_w) {
        ui_text(x, baseline, color, scale, text);
        return;
    }
    char cut[300];
    snprintf(cut, sizeof cut, "%s", text);
    size_t n = strlen(cut);
    while (n > 1) {
        // Back to the start of a UTF-8 character.
        do
            n--;
        while (n > 0 && (cut[n] & 0xC0) == 0x80);
        snprintf(cut + n, sizeof cut - n, "…");
        if (ui_text_width(scale, cut) <= max_w)
            break;
    }
    ui_text(x, baseline, color, scale, cut);
}

static uint32_t with_alpha(uint32_t c, float a)
{
    unsigned al = (unsigned)((float)(c >> 24) * (a < 0 ? 0 : a > 1 ? 1 : a));
    return (c & 0x00FFFFFFu) | (al << 24);
}

// Previous (dir -1) or next (1): two triangles and a bar.
static void skip_icon(float cx, float cy, float s, int dir, uint32_t c)
{
    float d = (float)dir;
    ui_triangle(cx - d * s, cy - s * 0.7f, cx - d * s, cy + s * 0.7f, cx, cy, c);
    ui_triangle(cx, cy - s * 0.7f, cx, cy + s * 0.7f, cx + d * s, cy, c);
    ui_rect((int)(cx + d * s) - (dir > 0 ? 0 : 6), (int)(cy - s * 0.7f), 6, (int)(s * 1.4f), c);
}

static void star_icon(float cx, float cy, float r, uint32_t c)
{
    float x[10], y[10];
    for (int i = 0; i < 10; i++) {
        float a = -1.5707963f + (float)i * 0.6283185f, k = i & 1 ? r * 0.45f : r;
        x[i] = cx + cosf(a) * k;
        y[i] = cy + sinf(a) * k;
    }
    for (int i = 0; i < 10; i++)
        ui_triangle(cx, cy, x[i], y[i], x[(i + 1) % 10], y[(i + 1) % 10], c);
}

static void clock_text(char *out, size_t size, int ms) { snprintf(out, size, "%d:%02d", ms / 60000, (ms / 1000) % 60); }

static void hud(int w, int h)
{
    player_state_t s;
    player_get(&s);
    if (s.changes != seen_changes) {
        seen_changes = s.changes;
        hud_show();
    }
    if (!s.has) {
        ui_text_centered(w / 2, h - 70, with_alpha(C_MUTED, 0.9f), 1.2f, T(T_TV_NOTHING));
        return;
    }
    // Fading out over the last half second.
    float a = (hud_until - ui_time()) / 0.5f;
    if (a <= 0.0f)
        return;
    a = a > 1.0f ? 1.0f : a;
    uint32_t text = with_alpha(C_TEXT, a), dim = with_alpha(C_MUTED, a);
    uint32_t box = with_alpha(RGBA8(0, 0, 0, 128), a);

    // Back, top left.
    ui_rect(30, 30, 132, 84, box);
    ui_triangle(58, 72, 78, 54, 78, 90, text);
    ui_glyph(122, 72, 15, G_B);
    // The StarTrack, top right.
    ui_rect(w - 162, 30, 132, 84, box);
    star_icon((float)(w - 122), 73, 26, with_alpha(s.track.starred ? C_ACCENT : C_TEXT, a));
    if (!s.track.starred)
        star_icon((float)(w - 122), 73, 17, with_alpha(RGBA8(10, 10, 24, 255), a));
    ui_glyph(w - 62, 72, 15, G_X);

    // The show's other buttons, in a slim row over the bar.
    int y = h - BAR_H;
    ui_rect(0, y - 52, w, 52, with_alpha(RGBA8(0, 0, 0, 90), a));
    const glyph_t g[] = { G_PLUS, G_MINUS, G_ZR, G_ZL, G_Y };
    const char *l[] = { T(T_STATS), T(T_ALL_SCENES), T(T_SCENE_NEXT), T(T_SCENE_PREV), T(T_SWITCH_SHOW) };
    int x = w - 48;
    for (int i = 0; i < 5; i++) {
        x -= ui_text_width(0.85f, l[i]);
        ui_text(x, y - 18, dim, 0.85f, l[i]);
        x -= 10 + ui_glyph_width(13, g[i]) / 2;
        ui_glyph(x, y - 25, 13, g[i]);
        x -= ui_glyph_width(13, g[i]) / 2 + 32;
    }

    // The bar: the progress along its top.
    ui_rect(0, y, w, BAR_H, with_alpha(RGBA8(0, 0, 0, 176), a));
    float k = s.duration_ms > 0 ? (float)s.position_ms / (float)s.duration_ms : 0.0f;
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    ui_rect(0, y, w, 6, with_alpha(RGBA8(255, 255, 255, 48), a));
    ui_rect(0, y, (int)((float)w * k), 6, with_alpha(C_ACCENT, a));

    // Previous, play/pause, next, each over its button.
    int cx = w - 3 * CELL - 40, cy = y + 78;
    float mid = (float)(cx + CELL * 3 / 2);
    skip_icon((float)(cx + CELL / 2), (float)cy, 28, -1, text);
    if (!s.playing) {
        ui_triangle(mid - 24, (float)(cy - 38), mid - 24, (float)(cy + 38), mid + 38, (float)cy, text);
    } else {
        ui_rect((int)mid - 26, cy - 34, 18, 68, text);
        ui_rect((int)mid + 8, cy - 34, 18, 68, text);
    }
    skip_icon((float)(cx + CELL * 5 / 2), (float)cy, 28, 1, text);
    ui_glyph(cx + CELL / 2, y + 158, 13, G_L);
    ui_glyph(cx + CELL * 3 / 2, y + 158, 15, G_A);
    ui_glyph(cx + CELL * 5 / 2, y + 158, 13, G_R);

    // What plays.
    int max_w = cx - 96;
    text_fit(48, y + 62, text, 1.7f, s.track.title, max_w);
    char line[400];
    snprintf(line, sizeof line, "%s%s%s", s.track.artist, s.track.album[0] ? "  ·  " : "", s.track.album);
    text_fit(48, y + 110, dim, 1.15f, line, max_w);
    if (s.error[0]) {
        text_fit(48, y + 156, with_alpha(C_ERROR, a), 1.0f, s.error, max_w);
        return;
    }
    char at[16], of[16];
    clock_text(at, sizeof at, s.position_ms);
    clock_text(of, sizeof of, s.duration_ms);
    if (s.buffering)
        snprintf(line, sizeof line, "%s", T(T_BUFFERING));
    else
        snprintf(line, sizeof line, "%s / %s%s%s", at, of, s.format && s.format[0] ? "  ·  " : "",
                 s.format ? s.format : "");
    ui_text(48, y + 156, dim, 1.0f, line);
}

void ui_tv_frame(void)
{
    int w, h;
    // Only while it is on screen (gfx_show): the app's screens are the other layout.
    if (gfx_shown() != GFX_TV)
        return;
    if (signin_is_home()) {
        app_stage = "viz_render";
        viz_render();
    }
    app_stage = "tv draw";
    gfx_screen(GFX_TV, RGBA8(0, 0, 0, 255), &w, &h);
    if (!signin_is_home()) {
        signin_tv(w, h);
    } else {
        viz_draw(w, h);
        hud(w, h);
    }
    ime_draw(GFX_TV);
    gfx_screen_done();
}

// ── The show full screen, the pad as its remote ─────────────────────────────────────────────────────────────────

// As the Symbian player's keys: ✕ play / pause, ← → (or L1 R1) previous / next song, △ StarTrack, ○ back; and the
// show's own: □ U4 EX ↔ HighPulse, L2 R2 scenes, the touch pad all scenes, OPTIONS statistics.
static int remote_frame(void)
{
    ui_begin_frame();
    int back = 0;
    if (ui_pressed(BTN_ALL))
        hud_show();
    if (ui_back())
        back = 1;
    else if (ui_pressed(BTN_A))
        player_toggle();
    else if (ui_pressed(BTN_R | BTN_RIGHT))
        player_next();
    else if (ui_pressed(BTN_L | BTN_LEFT))
        player_prev();
    else if (ui_pressed(BTN_X)) {
        player_state_t s;
        player_get(&s);
        if (s.has)
            player_star(s.track.id, !s.track.starred);
    } else if (ui_pressed(BTN_Y))
        viz_switch();
    else if (ui_pressed(BTN_ZR))
        viz_scene(1);
    else if (ui_pressed(BTN_ZL))
        viz_scene(-1);
    else if (ui_pressed(BTN_MINUS))
        viz_rotate();
    else if (ui_pressed(BTN_PLUS))
        viz_toggle_stats();
    ui_end_frame();
    return !back;
}

void tv_remote_loop(void)
{
    gfx_show(GFX_TV);
    hud_show();
    ui_new_screen(0);
    while (app_running() && remote_frame()) {
    }
    gfx_show(GFX_DRC);
    ui_new_screen(0);
}

void tv_command(const char *what)
{
    if (!strcmp(what, "next"))
        viz_scene(1);
    else if (!strcmp(what, "prev"))
        viz_scene(-1);
    else if (!strcmp(what, "rotate"))
        viz_rotate();
    else if (!strcmp(what, "switch"))
        viz_switch();
    else if (!strcmp(what, "stats"))
        viz_toggle_stats();
    else if (!strcmp(what, "hud"))
        hud_show();
}

void tv_describe(char *out, int size)
{
    snprintf(out, (size_t)size, "%s (%s)", viz_name(), viz_how());
}
