#include "tv.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "artwork.h"
#include "gfx.h"
#include "ime.h"
#include "log.h"
#include "player.h"
#include "signin.h"
#include "strings.h"
#include "ui.h"
#include "viz.h"

int app_running(void);

// What plays shows over the show for a while after it changes (and while paused), then fades.
#define OVERLAY_SECONDS 9.0f

static unsigned seen_changes;
static float shown_since;
static int was_playing;

void tv_init(void)
{
    viz_init();
}

void tv_shutdown(void)
{
    viz_shutdown();
}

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

// What plays, in the bottom-left corner: cover, title, artist · album, the time.
static void now_playing(int w, int h)
{
    player_state_t s;
    player_get(&s);
    float t = ui_time();
    if (s.changes != seen_changes || s.playing != was_playing) {
        seen_changes = s.changes;
        was_playing = s.playing;
        shown_since = t;
    }
    if (!s.has) {
        ui_text_centered(w / 2, h - 70, with_alpha(C_MUTED, 0.9f), 1.2f, T(T_TV_NOTHING));
        return;
    }
    float age = t - shown_since;
    float a = (!s.playing || viz_stats_shown()) ? 1.0f : age < OVERLAY_SECONDS ? 1.0f : 1.0f - (age - OVERLAY_SECONDS) / 1.5f;
    if (a <= 0.0f)
        return;
    int pad = 48, art = 150, x = pad + art + 28, y = h - pad - art;
    // A dark band behind, so the text reads over any scene.
    for (int i = 0; i < 12; i++)
        ui_rect(0, h - 260 + i * 22, w, 22, with_alpha(RGBA8(0, 0, 0, 255), a * 0.06f * (float)i));
    gfx_texture *cover = art_get(s.track.art, 256);
    ui_rect(pad - 2, y - 2, art + 4, art + 4, with_alpha(RGBA8(255, 255, 255, 40), a));
    if (cover)
        gfx_draw(cover, (float)pad, (float)y, (float)art, (float)art, with_alpha(RGBA8(255, 255, 255, 255), a));
    else
        ui_rect(pad, y, art, art, with_alpha(RGBA8(40, 38, 82, 255), a));
    int max_w = w - x - pad;
    text_fit(x, y + 46, with_alpha(C_TEXT, a), 1.9f, s.track.title, max_w);
    char line[400];
    snprintf(line, sizeof line, "%s%s%s", s.track.artist, s.track.album[0] ? "  ·  " : "", s.track.album);
    text_fit(x, y + 88, with_alpha(C_MUTED, a), 1.25f, line, max_w);
    // The time and a thin bar.
    int bar_y = y + art - 14, bar_w = max_w;
    float k = s.duration_ms > 0 ? (float)s.position_ms / (float)s.duration_ms : 0.0f;
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    ui_rect(x, bar_y, bar_w, 5, with_alpha(RGBA8(255, 255, 255, 50), a));
    ui_rect(x, bar_y, (int)((float)bar_w * k), 5, with_alpha(C_ACCENT_2, a));
    char tm[64];
    snprintf(tm, sizeof tm, "%d:%02d / %d:%02d%s", s.position_ms / 60000, (s.position_ms / 1000) % 60, s.duration_ms / 60000,
             (s.duration_ms / 1000) % 60, s.playing ? "" : "   ❚❚");
    ui_text(x, bar_y - 12, with_alpha(C_MUTED, a), 1.0f, tm);
    if (s.format && s.format[0]) {
        int fw = ui_text_width(0.9f, s.format);
        ui_text(x + bar_w - fw, bar_y - 12, with_alpha(C_ACCENT_2, a), 0.9f, s.format);
    }
}

static void remote_hints(int w, int h);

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
        now_playing(w, h);
        remote_hints(w, h);
    }
    ime_draw(GFX_TV);
    gfx_screen_done();
}

// ── The show full screen, the pad as its remote ─────────────────────────────────────────────────────────────────

// The pad's buttons over the show (drawn while what plays is shown): ○ back, △ stats, □ all scenes, ✕ U4 EX ↔
// HighPulse, R1 / L1 next / previous song, R2 / L2 (or ← →) next / previous scene.
static float hints_until;

static void remote_hints(int w, int h)
{
    if (ui_time() > hints_until && !viz_stats_shown())
        return;
    glyph_t g[] = { G_B, G_X, G_Y, G_A, G_R, G_L };
    const char *l[] = { T(T_BACK), T(T_STATS), T(T_ALL_SCENES), T(T_SWITCH_SHOW), "▶▶", "◀◀" };
    int x = w - 40;
    for (int i = 0; i < 6; i++) {
        int tw = ui_text_width(0.85f, l[i]);
        x -= tw;
        ui_text(x, 44, C_TEXT, 0.85f, l[i]);
        x -= 10 + ui_glyph_width(13, g[i]) / 2;
        ui_glyph(x, 38, 13, g[i]);
        x -= ui_glyph_width(13, g[i]) / 2 + 28;
    }
    (void)h;
}

static int remote_frame(void)
{
    ui_begin_frame();
    int back = 0;
    if (ui_back() || ui_pressed(BTN_PLUS))
        back = 1;
    else if (ui_pressed(BTN_X))
        viz_toggle_stats();
    else if (ui_pressed(BTN_Y))
        viz_rotate();
    else if (ui_pressed(BTN_A))
        viz_switch();
    else if (ui_pressed(BTN_R))
        player_next();
    else if (ui_pressed(BTN_L))
        player_prev();
    else if (ui_pressed(BTN_ZR | BTN_RIGHT))
        viz_scene(1);
    else if (ui_pressed(BTN_ZL | BTN_LEFT))
        viz_scene(-1);
    else if (ui_pressed(BTN_UP | BTN_DOWN | BTN_MINUS))
        hints_until = ui_time() + 6.0f;
    ui_end_frame();
    return !back;
}

void tv_remote_loop(void)
{
    gfx_show(GFX_TV);
    hints_until = ui_time() + 6.0f;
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
}

void tv_describe(char *out, int size)
{
    snprintf(out, (size_t)size, "%s (%s)", viz_name(), viz_how());
}
