// The app's screens' building blocks on the GamePad (src/gfx.c): input (the GamePad's buttons, sticks and touch screen, and
// every Wii Remote / Pro Controller / Classic Controller as the same buttons), text, buttons and fields, the Wii U's button
// glyphs, QR codes, and the system keyboard (swkbd, src/ime.cpp). Laid out in 960×544, the Vita player's screens' size,
// drawn scaled onto the GamePad's 854×480.
#ifndef ARCANIST_UI_H
#define ARCANIST_UI_H
#include <stdint.h>

#include "gfx.h"

#define UI_W 960
#define UI_H 544

// Colors (RGBA8).
#define C_TEXT RGBA8(244, 244, 255, 255)
#define C_MUTED RGBA8(160, 164, 196, 255)
#define C_ACCENT RGBA8(139, 99, 255, 255)
#define C_ACCENT_2 RGBA8(73, 211, 255, 255)
#define C_ERROR RGBA8(255, 120, 136, 255)
#define C_OK RGBA8(96, 226, 160, 255)
#define C_FIELD RGBA8(29, 31, 60, 255)
#define C_FIELD_FOCUS RGBA8(40, 38, 82, 255)

// Buttons: the PS4 pad's bits (scePad: DualShock 4, and the DualSense on a PS5), under the Wii U player's names so the
// screens read the same: A = ✕ (confirm), B = ○ (back), X = △, Y = □, L/R = L1/R1, ZL/ZR = L2/R2, PLUS = OPTIONS,
// MINUS = the touch pad's click.
#define BTN_A 0x4000u
#define BTN_B 0x2000u
#define BTN_X 0x1000u
#define BTN_Y 0x8000u
#define BTN_L 0x0400u
#define BTN_R 0x0800u
#define BTN_ZL 0x0100u
#define BTN_ZR 0x0200u
#define BTN_PLUS 0x0008u
#define BTN_MINUS 0x100000u
#define BTN_UP 0x0010u
#define BTN_DOWN 0x0040u
#define BTN_LEFT 0x0080u
#define BTN_RIGHT 0x0020u
#define BTN_STICK_L 0x0002u
#define BTN_STICK_R 0x0004u
#define BTN_ALL (BTN_A | BTN_B | BTN_X | BTN_Y | BTN_L | BTN_R | BTN_ZL | BTN_ZR | BTN_PLUS | BTN_MINUS | BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT | BTN_STICK_L | BTN_STICK_R)

// Text: the Vita's scale 1.0 is this many layout pixels.
#define FONT_PX 20.0f

// The pad's buttons, under the Wii U player's names (G_A is ✕, G_B ○, G_X △, G_Y □, G_L/G_R L1/R1, G_ZL/G_ZR
// L2/R2, G_PLUS OPTIONS, G_MINUS the touch pad); the Vita's names are aliases with the same roles.
typedef enum { G_A, G_B, G_X, G_Y, G_L, G_R, G_ZL, G_ZR, G_PLUS, G_MINUS, G_NONE } glyph_t;
#define G_CROSS G_A
#define G_CIRCLE G_B
#define G_TRIANGLE G_X
#define G_SQUARE G_Y
#define G_START G_PLUS
#define G_SELECT G_MINUS

void ui_init(void);
// Reads the pad, the left stick and the touch screen. ui_begin_frame does it; screens that draw themselves (the show)
// call it alone.
void ui_input(void);
// ui_input, then starts drawing (vita2d). Call once a frame, then ui_end_frame.
void ui_begin_frame(void);
// Ends the GamePad's drawing, draws the TV (ui_tv_frame), shows both.
void ui_end_frame(void);
// The TV's frame: main.c draws it (now playing and PRO'VIZ, or the sign-in's code in big).
void ui_tv_frame(void);
// Input (none while the keyboard is open). Directions (D-pad or left stick) repeat while held.
int ui_pressed(unsigned buttons);

// Focus. Every ui_button and ui_field is an item, numbered in drawing order. A direction moves the focus to the nearest
// item that way (none: it stays); the confirm button activates the focused item; a tap activates the item it began and
// ended on, which takes the focus. Items show the confirm glyph while focused and look pressed under a finger.
// A different screen: forget the last one's items and focus item `focus`.
void ui_new_screen(int focus);
void ui_set_focus(int item);
int ui_focus(void);
// The confirm and back buttons as the system has them (A / B).
int ui_accept(void);
int ui_back(void);
glyph_t ui_accept_glyph(void);
glyph_t ui_back_glyph(void);
// A tap released inside the rectangle this frame.
int ui_tapped(int x, int y, int w, int h);
// Any tap this frame (where it was), and a horizontal swipe released this frame: -1 to the left, 1 to the right.
int ui_any_tap(int *x, int *y);
int ui_swipe(void);
// A finger is on the screen.
int ui_touching(void);
// Made-up input (the tour, the shot mode, ux0:data/arcanist/autotest.txt), added to the real one by the next
// ui_input: buttons held, and a finger at x, y (touch 1).
void ui_script(unsigned buttons, int touch, int x, int y);
// The finger: where it is now and where it went down (true while it is on the screen).
int ui_touch(int *x, int *y, int *start_x, int *start_y);
// A finger lifted this frame, where.
int ui_released(int *x, int *y);
// This touch scrolls (a list): it presses and activates nothing, and isn't a tap.
void ui_cancel_press(void);
// The next ui_input leaves these directions to the screen (ui_pressed) instead of moving the focus.
void ui_keep_dirs(unsigned dirs);

// Items of one's own (lists): registered like a button, without drawing it. `group` (not 0) joins a list's rows; a row
// outside clip_top..clip_bottom is hidden: only its own list's rows reach it, and no finger does. True when activated.
int ui_item(int x, int y, int w, int h, int group, int clip_top, int clip_bottom, int *focused, int *pressed);
// Items registered so far this frame: the next one's number.
int ui_item_count(void);
// Item `from` is item `to` from this frame on (a list that scrolled): its focus, press and activation go with it.
void ui_remap_focus(int from, int to);
// A filled triangle (icons).
void ui_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t color);
// A picture scaled into the box (its whole, centred), or a placeholder square while there is none.
void ui_picture(gfx_texture *t, int x, int y, int w, int h);
// Seconds since start (animations).
float ui_time(void);

void ui_background(void);
// The same for a screen of another size (the TV).
void ui_background_sized(int w, int h);
void ui_rect(int x, int y, int w, int h, uint32_t color);
void ui_text(int x, int baseline, uint32_t color, float scale, const char *text);
int ui_text_width(float scale, const char *text);
void ui_text_centered(int cx, int baseline, uint32_t color, float scale, const char *text);
// Wrapped to `width`; returns the y of the next line's baseline.
int ui_text_wrapped(int x, int baseline, int width, uint32_t color, float scale, const char *text);
void ui_glyph(int cx, int cy, int r, glyph_t g);
// How wide a glyph is drawn (the shoulder buttons, START and SELECT are wider than round).
int ui_glyph_width(int r, glyph_t g);
// A focusable button. True when activated (confirm while focused, or tapped).
int ui_button(int x, int y, int w, int h, const char *label);
// A focusable text field: its label above, the value (dots when `masked`) or the placeholder. True when activated.
int ui_field(int x, int y, int w, const char *label, const char *value, const char *placeholder, int masked);
// A focusable row of a list: a title and, under it, a dimmer line. True when activated.
int ui_list_item(int x, int y, int w, int h, const char *title, const char *subtitle);
// A button for touch only (not in the focus order), e.g. over the show. True when tapped.
int ui_touch_button(int x, int y, int w, int h, const char *label);
// Hints along the bottom: glyph and what it does, the first at the right. Returns the one tapped, or -1.
int ui_hints(const glyph_t *glyphs, const char *const *labels, int count);
// A QR code of `text`, `size` pixels square with its white margin. False when the text doesn't fit a QR code.
int ui_qr(const char *text, int x, int y, int size);
void ui_spinner(int cx, int cy, int r);

// The system keyboard. Types: text, password, number, address.
typedef enum { IME_TEXT, IME_PASSWORD, IME_NUMBER, IME_URL } ime_type_t;
typedef enum { IME_IDLE, IME_RUNNING, IME_DONE, IME_CANCELED } ime_state_t;
int ime_open(const char *title, const char *initial, ime_type_t type, int max_length);
// IME_DONE once (the text in `out`), then IME_IDLE.
ime_state_t ime_poll(char *out, int size);

#endif
