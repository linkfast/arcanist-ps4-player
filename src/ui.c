#include "ui.h"
#include "clock.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../third_party/qrcodegen/qrcodegen.h"
#include "autotest.h"
#include "ime.h"
#include "log.h"
#include <orbis/Pad.h>
#include <orbis/UserService.h>

static unsigned buttons, pressed;
static int pad_handle = -1;
static uint64_t start_us;

#define DIRS (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT)

static uint64_t now_us(void) { return clock_us(); }
// Held directions repeat: first after this long, then this often.
#define REPEAT_FIRST_US 380000ull
#define REPEAT_US 110000ull
// The left stick counts as the D-pad past this far from the middle (0..1).
#define STICK_DEAD 0.45f
// A tap may drift this far (pixels); further is a swipe.
#define TAP_SLOP 30
#define SWIPE_MIN 90

static unsigned held_dirs;
// The right stick (-1..1), for screens that use it.
float right_x, right_y;
static uint64_t dir_next;

// The front panel: where a touch began and where it is, and what was released this frame.
static int touching, down_x, down_y, last_x, last_y;
static int tap, tap_x, tap_y, swipe;
static int released, released_x, released_y;

// Focus: last frame's items (navigation and taps use them), this frame's as they are drawn.
#define MAX_ITEMS 96
typedef struct {
    int x, y, w, h;
    // A list's rows share a group; rows scrolled out of sight (hidden) are reached only from their own list, and a
    // finger reaches only the part of a row inside its list (clip_top..clip_bottom).
    int group, hidden, clip_top, clip_bottom;
} box_t;
static box_t items[MAX_ITEMS], last_items[MAX_ITEMS];
static int item_count, last_count;
static int focused, activated = -1, under_finger = -1;
static int forget_items;
// Directions the focus doesn't take next time (the screen uses them, e.g. to seek).
static unsigned kept_dirs;
// This touch is a scroll, not a press: no item is pressed or activated by it, and it isn't a tap.
static int press_cancelled;

static unsigned script_buttons;
static int script_touch, script_x, script_y;

void ui_script(unsigned b, int touch, int x, int y)
{
    script_buttons = b;
    script_touch = touch;
    script_x = x;
    script_y = y;
}

void ui_init(void)
{
    // The first user's pad (DualShock 4; a DualSense on a PS5).
    scePadInit();
    sceUserServiceInitialize(NULL);
    int user = -1;
    if (sceUserServiceGetInitialUser(&user) < 0)
        user = -1;
    pad_handle = scePadOpen(user, 0, 0, NULL);
    app_log("ui: pad %d for user %d", pad_handle, user);
    start_us = now_us();
}

float ui_time(void)
{
    return (float)(now_us() - start_us) / 1e6f;
}

static int inside(const box_t *b, int x, int y)
{
    return x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h;
}

// Where a finger reaches an item: its box, cut to its list.
static int touchable(const box_t *b, int x, int y)
{
    return !b->hidden && inside(b, x, y) && y >= b->clip_top && y < b->clip_bottom;
}

static int item_at(int x, int y)
{
    for (int i = 0; i < last_count; i++)
        if (touchable(&last_items[i], x, y))
            return i;
    return -1;
}

static int absolute(int v)
{
    return v < 0 ? -v : v;
}

// The nearest item in a direction from the focused one: its centre must lie that way; distance along the direction
// counts once, across it twice (so the item straight ahead wins over a closer one off to the side).
static int toward(unsigned dir)
{
    if (focused < 0 || focused >= last_count)
        return last_count ? 0 : -1;
    const box_t *f = &last_items[focused];
    int fx = f->x + f->w / 2, fy = f->y + f->h / 2;
    int best = -1, best_score = 0;
    for (int i = 0; i < last_count; i++) {
        if (i == focused)
            continue;
        const box_t *b = &last_items[i];
        if (b->hidden && (!b->group || b->group != f->group))
            continue;
        int dx = b->x + b->w / 2 - fx, dy = b->y + b->h / 2 - fy;
        int along = dir == BTN_UP ? -dy : dir == BTN_DOWN ? dy : dir == BTN_LEFT ? -dx : dx;
        int across = (dir == BTN_UP || dir == BTN_DOWN) ? dx : dy;
        if (along <= 0)
            continue;
        int score = along + 2 * absolute(across);
        if (best < 0 || score < best_score)
            best = i, best_score = score;
    }
    return best;
}

void ui_input(void)
{
    autotest_step();
    OrbisPadData pad;
    memset(&pad, 0, sizeof pad);
    int have_pad = pad_handle >= 0 && scePadReadState(pad_handle, &pad) == 0 && pad.connected;
    unsigned now_buttons = (have_pad ? pad.buttons : 0) & BTN_ALL;
    // Sticks: 0..255, 128 in the middle.
    float sx = have_pad ? ((float)pad.leftStick.x - 128.0f) / 128.0f : 0.0f;
    float sy = have_pad ? ((float)pad.leftStick.y - 128.0f) / 128.0f : 0.0f;
    right_x = have_pad ? ((float)pad.rightStick.x - 128.0f) / 128.0f : 0.0f;
    right_y = have_pad ? ((float)pad.rightStick.y - 128.0f) / 128.0f : 0.0f;
    now_buttons |= script_buttons;
    // The left stick as the D-pad, by its dominant axis.
    if (sx * sx + sy * sy > STICK_DEAD * STICK_DEAD) {
        if (fabsf(sx) > fabsf(sy))
            now_buttons |= sx < 0 ? BTN_LEFT : BTN_RIGHT;
        else
            now_buttons |= sy < 0 ? BTN_UP : BTN_DOWN;
    }
    pressed = now_buttons & ~buttons & ~DIRS;
    buttons = now_buttons;
    unsigned dirs = now_buttons & DIRS, fresh = dirs & ~held_dirs, repeat = 0;
    uint64_t now = now_us();
    if (fresh) {
        repeat = fresh;
        dir_next = now + REPEAT_FIRST_US;
    } else if (dirs && now >= dir_next) {
        repeat = dirs;
        dir_next = now + REPEAT_US;
    }
    held_dirs = dirs;
    pressed |= repeat;

    tap = swipe = released = 0;
    // No touch screen: a finger only in scripts (autotest).
    int finger = 0, fx = 0, fy = 0;
    if (script_touch) {
        finger = 1;
        fx = script_x;
        fy = script_y;
    }
    if (finger) {
        last_x = fx;
        last_y = fy;
        if (!touching) {
            down_x = last_x;
            down_y = last_y;
            press_cancelled = 0;
        }
        touching = 1;
    } else if (touching) {
        touching = 0;
        released = 1;
        released_x = last_x;
        released_y = last_y;
        int dx = last_x - down_x, dy = last_y - down_y;
        if (press_cancelled) {
            // A scroll ends: nothing else.
        } else if (dx * dx + dy * dy < TAP_SLOP * TAP_SLOP) {
            tap = 1;
            tap_x = down_x;
            tap_y = down_y;
        } else if (absolute(dx) > SWIPE_MIN && absolute(dx) > 2 * absolute(dy)) {
            swipe = dx < 0 ? -1 : 1;
        }
    }
    if (ime_running()) {
        pressed = 0;
        tap = swipe = released = 0;
        touching = 0;
    }

    // Focus: last frame's items are the ones on screen.
    memcpy(last_items, items, sizeof items);
    last_count = forget_items ? 0 : item_count;
    forget_items = 0;
    item_count = 0;
    activated = -1;
    under_finger = -1;
    if (last_count) {
        if (focused >= last_count)
            focused = last_count - 1;
        static const unsigned order[4] = { BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT };
        for (int i = 0; i < 4; i++)
            if ((pressed & order[i]) && !(kept_dirs & order[i])) {
                int next = toward(order[i]);
                if (next >= 0)
                    focused = next;
            }
        if (ui_accept())
            activated = focused;
        // A finger pressing an item; released on the same one, it activates it.
        int down_item = press_cancelled ? -1 : item_at(down_x, down_y);
        if (touching && down_item >= 0 && touchable(&last_items[down_item], last_x, last_y))
            under_finger = down_item;
        if (released && down_item >= 0 && touchable(&last_items[down_item], released_x, released_y)) {
            activated = down_item;
            focused = down_item;
        }
    }
    kept_dirs = 0;
}

void ui_keep_dirs(unsigned dirs)
{
    kept_dirs = dirs;
}

void ui_cancel_press(void)
{
    if (touching) {
        press_cancelled = 1;
        under_finger = -1;
    }
}

int ui_touch(int *x, int *y, int *start_x, int *start_y)
{
    if (x)
        *x = last_x;
    if (y)
        *y = last_y;
    if (start_x)
        *start_x = down_x;
    if (start_y)
        *start_y = down_y;
    return touching;
}

int ui_released(int *x, int *y)
{
    if (released) {
        if (x)
            *x = released_x;
        if (y)
            *y = released_y;
    }
    return released;
}

int ui_item_count(void)
{
    return item_count;
}

void ui_remap_focus(int from, int to)
{
    if (focused == from)
        focused = to;
    if (activated == from)
        activated = to;
    if (under_finger == from)
        under_finger = to;
}

void ui_begin_frame(void)
{
    app_stage = "input";
    ui_input();
    app_stage = "gamepad";
    gfx_begin();
    gfx_screen(GFX_DRC, RGBA8(10, 11, 28, 255), NULL, NULL);
}

void ui_end_frame(void)
{
    ime_draw(GFX_DRC);
    gfx_screen_done();
    app_stage = "tv";
    ui_tv_frame();
    gfx_end();
}

void ui_new_screen(int focus)
{
    // This frame's items so far belong to the screen being left.
    forget_items = 1;
    focused = focus;
    activated = -1;
}

void ui_set_focus(int item)
{
    focused = item;
}

int ui_focus(void)
{
    return focused;
}

int ui_pressed(unsigned b)
{
    return (pressed & b) != 0;
}

int ui_accept(void)
{
    return ui_pressed(BTN_A);
}

int ui_back(void)
{
    return ui_pressed(BTN_B);
}

glyph_t ui_accept_glyph(void)
{
    return G_A;
}

glyph_t ui_back_glyph(void)
{
    return G_B;
}

int ui_tapped(int x, int y, int w, int h)
{
    return tap && tap_x >= x && tap_x < x + w && tap_y >= y && tap_y < y + h;
}

int ui_any_tap(int *x, int *y)
{
    if (tap) {
        if (x)
            *x = tap_x;
        if (y)
            *y = tap_y;
    }
    return tap;
}

int ui_swipe(void)
{
    return swipe;
}

int ui_touching(void)
{
    return touching;
}

int ui_item(int x, int y, int w, int h, int group, int clip_top, int clip_bottom, int *is_focused, int *is_pressed)
{
    int id = item_count;
    int hidden = y + h <= clip_top || y >= clip_bottom;
    if (item_count < MAX_ITEMS)
        items[item_count++] = (box_t){ x, y, w, h, group, hidden, clip_top, clip_bottom };
    *is_focused = id == focused;
    *is_pressed = id == under_finger;
    return id == activated;
}

// Registers an item: whether it is focused and under a finger; true when it is activated this frame.
static int item(int x, int y, int w, int h, int *is_focused, int *is_pressed)
{
    return ui_item(x, y, w, h, 0, -100000, 100000, is_focused, is_pressed);
}

void ui_rect(int x, int y, int w, int h, uint32_t color)
{
    gfx_rect((float)x, (float)y, (float)w, (float)h, color);
}

void ui_background(void)
{
    ui_background_sized(UI_W, UI_H);
}

void ui_background_sized(int w, int h)
{
    // Night blue, a little lighter at the top, and a soft violet glow that drifts.
    int band = (h + 16) / 17;
    for (int i = 0; i < 17; i++) {
        int y = i * band;
        int k = 17 - i;
        ui_rect(0, y, w, band, RGBA8(11 + k / 3, 13 + k / 3, 31 + k, 255));
    }
    float t = ui_time();
    float gx = w * 0.79f + 60 * sinf(t * 0.15f), gy = h * 0.2f + 30 * cosf(t * 0.11f);
    for (int r = 260; r > 0; r -= 20)
        gfx_circle(gx, gy, (float)r, RGBA8(110, 70, 230, 6));
}

void ui_text(int x, int baseline, uint32_t color, float scale, const char *text)
{
    if (text)
        gfx_text(x, baseline, color, FONT_PX * (scale), text);
}

int ui_text_width(float scale, const char *text)
{
    return text ? (int)gfx_text_width(FONT_PX * (scale), text) : 0;
}

void ui_text_centered(int cx, int baseline, uint32_t color, float scale, const char *text)
{
    ui_text(cx - ui_text_width(scale, text) / 2, baseline, color, scale, text);
}

int ui_text_wrapped(int x, int baseline, int width, uint32_t color, float scale, const char *text)
{
    int line_h = (int)(28 * scale);
    char line[512];
    const char *p = text;
    while (*p) {
        // The longest run of words that fits.
        size_t fit = 0, i = 0;
        for (;;) {
            while (p[i] && p[i] != ' ')
                i++;
            if (i >= sizeof line)
                break;
            memcpy(line, p, i);
            line[i] = 0;
            if (fit && ui_text_width(scale, line) > width)
                break;
            fit = i;
            if (!p[i])
                break;
            i++;
        }
        if (!fit)
            fit = strlen(p) < sizeof line - 1 ? strlen(p) : sizeof line - 1;
        memcpy(line, p, fit);
        line[fit] = 0;
        ui_text(x, baseline, color, scale, line);
        baseline += line_h;
        p += fit;
        while (*p == ' ')
            p++;
    }
    return baseline;
}

static const char *glyph_label(glyph_t g)
{
    switch (g) {
    case G_A: return "x";
    case G_B: return "o";
    case G_X: return "^";
    case G_Y: return "[]";
    case G_L: return "L1";
    case G_R: return "R1";
    case G_ZL: return "L2";
    case G_ZR: return "R2";
    case G_PLUS: return "OPTIONS";
    case G_MINUS: return "TOUCH";
    default: return NULL;
    }
}

static int round_glyph(glyph_t g)
{
    return g == G_A || g == G_B || g == G_X || g == G_Y;
}

int ui_glyph_width(int r, glyph_t g)
{
    const char *label = glyph_label(g);
    if (!label || round_glyph(g))
        return 2 * r;
    int w = ui_text_width(0.6f, label) + r;
    return w < 2 * r + 6 ? 2 * r + 6 : w;
}

// The face buttons as the pad draws them: a ✕, a ○, a △ and a □ in their colours on a dark disc.
void ui_glyph(int cx, int cy, int r, glyph_t g)
{
    const char *label = glyph_label(g);
    if (!label)
        return;
    uint32_t c = RGBA8(24, 24, 40, 255), ink = RGBA8(220, 222, 244, 255);
    float x = (float)cx, y = (float)cy, k = (float)r * 0.5f, t = (float)r * 0.18f;
    if (round_glyph(g)) {
        gfx_circle(x, y, (float)r, RGBA8(70, 72, 104, 255));
        gfx_circle(x, y, (float)r - 1.5f, c);
        switch (g) {
        case G_A: {
            uint32_t col = RGBA8(124, 178, 232, 255);
            gfx_line(x - k, y - k, x + k, y + k, t, col);
            gfx_line(x - k, y + k, x + k, y - k, t, col);
            break;
        }
        case G_B: {
            uint32_t col = RGBA8(255, 102, 102, 255);
            gfx_circle(x, y, k * 1.05f, col);
            gfx_circle(x, y, k * 1.05f - t, c);
            break;
        }
        case G_X: {
            uint32_t col = RGBA8(64, 226, 160, 255);
            float h = k * 1.1f;
            float ax = x, ay = y - h, bx = x + h * 0.95f, by = y + h * 0.6f, qx = x - h * 0.95f, qy = by;
            gfx_line(ax, ay, bx, by, t, col);
            gfx_line(bx, by, qx, qy, t, col);
            gfx_line(qx, qy, ax, ay, t, col);
            break;
        }
        default: {
            uint32_t col = RGBA8(255, 105, 248, 255);
            float h = k * 0.9f;
            gfx_rect(x - h, y - h, 2 * h, t, col);
            gfx_rect(x - h, y + h - t, 2 * h, t, col);
            gfx_rect(x - h, y - h, t, 2 * h, col);
            gfx_rect(x + h - t, y - h, t, 2 * h, col);
            break;
        }
        }
        return;
    }
    // A rounded pill with the button's name.
    int w = ui_glyph_width(r, g), h = 2 * r - 2;
    float x0 = cx - w / 2.0f, y0 = cy - h / 2.0f, rr = h / 2.0f;
    gfx_circle(x0 + rr, y, rr, c);
    gfx_circle(x0 + w - rr, y, rr, c);
    gfx_rect(x0 + rr, y0, w - 2 * rr, (float)h, c);
    ui_text_centered(cx, cy + 5, ink, 0.6f, label);
}

static void frame_rect(int x, int y, int w, int h, int t, uint32_t c)
{
    ui_rect(x, y, w, t, c);
    ui_rect(x, y + h - t, w, t, c);
    ui_rect(x, y, t, h, c);
    ui_rect(x + w - t, y, t, h, c);
}

static void draw_button(int x, int y, int w, int h, const char *label, glyph_t g, int focus, int down)
{
    uint32_t fill = down ? RGBA8(110, 78, 220, 255) : focus ? C_ACCENT : C_FIELD;
    ui_rect(x, y, w, h, fill);
    if (focus && !down)
        frame_rect(x - 3, y - 3, w + 6, h + 6, 2, RGBA8(190, 170, 255, 150));
    int tw = ui_text_width(1.0f, label) + (g != G_NONE ? 34 : 0);
    int tx = x + (w - tw) / 2;
    if (g != G_NONE) {
        ui_glyph(tx + 12, y + h / 2, 12, g);
        tx += 34;
    }
    ui_text(tx, y + h / 2 + 8, C_TEXT, 1.0f, label);
}

int ui_button(int x, int y, int w, int h, const char *label)
{
    int f, down;
    int act = item(x, y, w, h, &f, &down);
    draw_button(x, y, w, h, label, f ? ui_accept_glyph() : G_NONE, f, down);
    return act;
}

int ui_list_item(int x, int y, int w, int h, const char *title, const char *subtitle)
{
    int f, down;
    int act = item(x, y, w, h, &f, &down);
    ui_rect(x, y, w, h, down ? RGBA8(52, 48, 104, 255) : f ? C_FIELD_FOCUS : C_FIELD);
    ui_rect(x, y, 4, h, f ? C_ACCENT : RGBA8(70, 72, 110, 255));
    if (f)
        frame_rect(x - 3, y - 3, w + 6, h + 6, 2, RGBA8(190, 170, 255, 150));
    ui_text(x + 20, y + h / 2 - 2, C_TEXT, 1.0f, title);
    ui_text(x + 20, y + h / 2 + 20, C_MUTED, 0.8f, subtitle);
    if (f)
        ui_glyph(x + w - 26, y + h / 2, 12, ui_accept_glyph());
    return act;
}

static int within(int x, int y, int w, int h, int px, int py)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

int ui_touch_button(int x, int y, int w, int h, const char *label)
{
    int down = touching && within(x, y, w, h, down_x, down_y) && within(x, y, w, h, last_x, last_y);
    ui_rect(x, y, w, h, down ? RGBA8(110, 78, 220, 230) : RGBA8(20, 20, 40, 190));
    ui_text_centered(x + w / 2, y + h / 2 + 8, C_TEXT, 1.0f, label);
    return released && within(x, y, w, h, down_x, down_y) && within(x, y, w, h, released_x, released_y);
}

int ui_field(int x, int y, int w, const char *label, const char *value, const char *placeholder, int masked)
{
    ui_text(x, y, C_MUTED, 0.85f, label);
    int fy = y + 10, fh = 46;
    int focus, down;
    int act = item(x, fy, w, fh, &focus, &down);
    ui_rect(x, fy, w, fh, down ? RGBA8(52, 48, 104, 255) : focus ? C_FIELD_FOCUS : C_FIELD);
    ui_rect(x, fy + fh - 2, w, 2, focus ? C_ACCENT_2 : RGBA8(70, 72, 110, 255));
    if (focus)
        frame_rect(x - 3, fy - 3, w + 6, fh + 6, 2, RGBA8(73, 211, 255, 110));
    char shown[160];
    if (value && value[0]) {
        if (masked) {
            size_t n = strlen(value);
            if (n > 40)
                n = 40;
            // A dot is three bytes in UTF-8.
            shown[0] = 0;
            for (size_t i = 0; i < n; i++)
                strcat(shown, "\xE2\x80\xA2");
        } else {
            snprintf(shown, sizeof shown, "%s", value);
        }
        ui_text(x + 14, fy + 31, C_TEXT, 1.0f, shown);
    } else if (placeholder) {
        ui_text(x + 14, fy + 31, RGBA8(110, 112, 150, 255), 1.0f, placeholder);
    }
    // The confirm glyph at the end of a focused field: it opens the keyboard.
    if (focus)
        ui_glyph(x + w - 22, fy + fh / 2, 11, ui_accept_glyph());
    return act;
}

int ui_hints(const glyph_t *glyphs, const char *const *labels, int count)
{
    int x = UI_W - 24, y = UI_H - 26, tapped = -1;
    ui_rect(0, UI_H - 52, UI_W, 1, RGBA8(60, 60, 100, 255));
    for (int i = 0; i < count; i++) {
        int tw = ui_text_width(0.85f, labels[i]);
        int gw = ui_glyph_width(11, glyphs[i]);
        // The hint's touch area: its glyph and label, the bar's height.
        int hx = x - tw - 11 - gw, hw = tw + 11 + gw + 10;
        int down = touching && within(hx, UI_H - 52, hw, 52, down_x, down_y) && within(hx, UI_H - 52, hw, 52, last_x, last_y);
        if (down)
            ui_rect(hx, UI_H - 50, hw, 50, RGBA8(110, 78, 220, 120));
        x -= tw;
        ui_text(x, y + 7, down ? C_TEXT : C_MUTED, 0.85f, labels[i]);
        x -= 11 + gw / 2;
        ui_glyph(x, y, 11, glyphs[i]);
        x -= gw / 2 - 11;
        if (released && within(hx, UI_H - 52, hw, 52, down_x, down_y) && within(hx, UI_H - 52, hw, 52, released_x, released_y))
            tapped = i;
        x -= 34;
    }
    return tapped;
}

int ui_qr(const char *text, int x, int y, int size)
{
    // The last code drawn, kept (a screen draws the same one every frame).
    static char last[600];
    static gfx_texture *tex;
    static int modules;
    if (!tex || strcmp(last, text)) {
        uint8_t qr[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
        if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                  qrcodegen_Mask_AUTO, true))
            return 0;
        if (tex)
            gfx_texture_free(tex);
        int n = qrcodegen_getSize(qr);
        modules = n + 8; // a quiet zone of four modules each side
        tex = gfx_texture_new(modules, modules, NULL);
        if (!tex)
            return 0;
        int pitch;
        uint32_t *px = gfx_texture_pixels(tex, &pitch);
        for (int yy = 0; yy < modules; yy++)
            for (int xx = 0; xx < modules; xx++) {
                int dark = xx >= 4 && yy >= 4 && xx < n + 4 && yy < n + 4 && qrcodegen_getModule(qr, xx - 4, yy - 4);
                px[yy * pitch + xx] = dark ? 0xFF000000u : 0xFFFFFFFFu; // R, G, B, A bytes
            }
        gfx_texture_changed(tex);
        gfx_texture_nearest(tex, 1);
        snprintf(last, sizeof last, "%s", text);
    }
    // Whole pixels a module where it fits.
    int k = size / modules;
    int drawn = k >= 1 ? k * modules : size;
    gfx_draw(tex, (float)(x + (size - drawn) / 2), (float)(y + (size - drawn) / 2), (float)drawn, (float)drawn, RGBA8(255, 255, 255, 255));
    return 1;
}

void ui_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t color)
{
    gfx_triangle(x0, y0, x1, y1, x2, y2, color);
}

void ui_picture(gfx_texture *t, int x, int y, int w, int h)
{
    if (!t) {
        ui_rect(x, y, w, h, RGBA8(36, 38, 72, 255));
        // A note: the music's placeholder.
        float cx = x + w * 0.5f, cy = y + h * 0.5f, r = (w < h ? w : h) * 0.12f;
        gfx_circle(cx - r * 0.6f, cy + r * 1.2f, r, RGBA8(90, 88, 150, 255));
        ui_rect((int)(cx + r * 0.25f), (int)(cy - r * 2.4f), (int)(r * 0.4f) + 1, (int)(r * 3.6f), RGBA8(90, 88, 150, 255));
        return;
    }
    float tw = (float)gfx_texture_width(t), th = (float)gfx_texture_height(t);
    float k = (float)w / tw < (float)h / th ? (float)w / tw : (float)h / th;
    float dw = tw * k, dh = th * k;
    gfx_draw(t, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh, RGBA8(255, 255, 255, 255));
}

void ui_spinner(int cx, int cy, int r)
{
    float t = ui_time() * 5.0f;
    for (int i = 0; i < 8; i++) {
        float a = i * 0.785398f;
        float k = fmodf(t - i + 16.0f, 8.0f) / 8.0f;
        gfx_circle(cx + cosf(a) * r, cy + sinf(a) * r, 3.5f, RGBA8(170, 150, 255, (int)(60 + 195 * (1 - k))));
    }
}

// UTF-8 ↔ UTF-16 (the dialog's).

