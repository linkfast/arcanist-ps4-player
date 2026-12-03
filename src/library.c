#include "library.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arcanist.h"
#include "artwork.h"
#include "catalog.h"
#include "job.h"
#include "offline.h"
#include "player.h"
#include "strings.h"
#include "ui.h"

// ── Layout (960×544): the side bar, the view, the bar along the bottom (the track playing, then the hints).
#define SIDE_X 16
#define SIDE_W 184
#define SIDE_Y 74
#define SIDE_STEP 41
#define SIDE_H 37
#define MAIN_X 216
#define MAIN_W 728
#define TITLE_Y 102
#define LIST_TOP 140
#define LIST_BOTTOM 484
#define ROW_H 58
#define BAR_Y (UI_H - 52)

typedef enum { SEC_SEARCH, SEC_ARTISTS, SEC_ALBUMS, SEC_SONGS, SEC_PLAYLISTS, SEC_STARRED, SEC_DOWNLOADS, SEC_NOW, SEC_PROVIZ, SEC_ACCOUNT, N_SIDE } section_t;

static const text_t SECTION_NAMES[N_SIDE] = { T_SEARCH, T_ARTISTS, T_ALBUMS, T_SONGS, T_PLAYLISTS, T_STARTRACKS, T_DOWNLOADS, T_NOW_PLAYING, T_PROVIZ, T_ACCOUNT };

// ── A list that scrolls: the rows near the one focused (and those on screen) are items; the others aren't drawn.
#define WINDOW 48

typedef struct {
    int sel;
    float scroll, velocity;
    int dragging;
    float drag_scroll;
    int first_id, drawn;
    int rows_of[WINDOW];
} listview_t;

typedef struct {
    int count;
    int (*selectable)(void *ctx, int row);
    void (*draw)(void *ctx, int row, int x, int y, int w, int h, int focused, int pressed);
    void *ctx;
} rows_t;

typedef enum { V_LIST, V_NOW, V_QUEUE, V_ACCOUNT } view_kind_t;

typedef struct {
    view_kind_t kind;
    int serial, gen;
    cat_list_t list;
    int search; // a search field above the list
    char title[128], sub[160], art[40];
    listview_t lv;
    int loading, failed;
    char err[160];
    int grab; // focus the first row (1) or the remembered one (2) once there are rows
    unsigned built; // a Downloads list: offline_version() it was made at
} view_t;

static view_t roots[N_SIDE];
#define POOL 8
static view_t pushed[POOL];
static view_t *stack[POOL + 1];
static int depth;
static section_t section;
static int serials;

static player_state_t now;
// START from now playing goes back to this section.
static section_t back_section = SEC_ALBUMS;
// What the frame ends in, besides staying.
static int wants_show, wants_sign_out;
// The server can't be reached: only what is on the card plays; it is tried again now and then.
static int offline;
static float reconnect_at;
static int reconnecting;
static arc_result_t reconnect_result;
static void root_init(section_t s);
static void open_section(section_t s, int focus_content);
static void say(const char *text);

static void reconnect_work(void *unused)
{
    (void)unused;
    reconnect_result = arc_auth_reconnect();
}

static void go_offline(void)
{
    if (offline)
        return;
    offline = 1;
    player_set_offline(1);
    reconnect_at = ui_time() + 10.0f;
}

// The screen turned off from now playing (the music goes on): any button or touch turns it on.
static int screen_off;
static char toast[200];
static float toast_until;

// ── Loading a page (a job: blocks on HTTP).

static struct {
    int serial, gen;
    cat_list_t req, page;
    arc_result_t r;
    char err[160];
} lw;
static int loading_serial;

static void load_work(void *unused)
{
    (void)unused;
    lw.r = cat_list_load(&lw.req, &lw.page, lw.err, sizeof lw.err);
}

// A Downloads list, made again from the card (as downloads come in).
static void rebuild_offline(view_t *v)
{
    char id[40];
    snprintf(id, sizeof id, "%s", v->list.id);
    list_kind_t kind = v->list.kind;
    cat_list_free(&v->list);
    if (kind == LIST_OFFLINE)
        offline_list(&v->list);
    else
        offline_list_tracks(id, &v->list);
    v->built = offline_version();
    v->loading = v->failed = 0;
    if (v->lv.sel >= v->list.count)
        v->lv.sel = v->list.count ? v->list.count - 1 : 0;
}

static void request_load(view_t *v)
{
    if (v->kind == V_LIST && (v->list.kind == LIST_OFFLINE || v->list.kind == LIST_OFFLINE_TRACKS)) {
        rebuild_offline(v);
        return;
    }
    // Offline, the server's lists wait for the connection.
    if (v->kind != V_LIST || offline || loading_serial || job_busy() || reconnecting)
        return;
    if (v->list.kind == LIST_SEARCH && !v->list.query[0])
        return;
    lw.serial = v->serial;
    lw.gen = v->gen;
    // Only its kind, id, query and cursor are read.
    lw.req = v->list;
    if (job_start(load_work, NULL)) {
        loading_serial = v->serial;
        v->loading = 1;
        v->failed = 0;
    }
}

static view_t *find_view(int serial)
{
    for (int i = 0; i < N_SIDE; i++)
        if (roots[i].serial == serial)
            return &roots[i];
    for (int i = 0; i < POOL; i++)
        if (pushed[i].serial == serial)
            return &pushed[i];
    return NULL;
}

static void poll_load(void)
{
    if (!loading_serial || job_busy())
        return;
    view_t *v = find_view(loading_serial);
    loading_serial = 0;
    if (!v || v->gen != lw.gen) {
        cat_list_free(&lw.page);
        if (v)
            v->loading = 0;
        return;
    }
    v->loading = 0;
    if (lw.r == ARC_OK) {
        cat_list_join(&v->list, &lw.page);
    } else {
        cat_list_free(&lw.page);
        v->failed = 1;
        snprintf(v->err, sizeof v->err, "%s", lw.err[0] ? lw.err : "?");
        if (lw.r == ARC_UNREACHABLE)
            go_offline();
    }
}

// Offline: the server tried again now and then; back, the lists are asked again and the plays heard meanwhile sent.
static void poll_reconnect(void)
{
    if (reconnecting && !job_busy()) {
        reconnecting = 0;
        if (reconnect_result == ARC_OK) {
            offline = 0;
            player_set_offline(0);
            player_send_saved_plays();
            for (int i = SEC_SEARCH; i <= SEC_STARRED; i++)
                if (roots[i].serial && (!roots[i].list.count || roots[i].failed))
                    root_init((section_t)i);
            if (section <= SEC_STARRED && depth == 1)
                open_section(section, ui_focus() >= N_SIDE);
            say(T(T_RECONNECTED));
        } else {
            reconnect_at = ui_time() + 30.0f;
        }
    }
    if (offline && !reconnecting && !loading_serial && !job_busy() && ui_time() >= reconnect_at && job_start(reconnect_work, NULL))
        reconnecting = 1;
}

// ── Views.

static void view_reset(view_t *v)
{
    cat_list_free(&v->list);
    memset(v, 0, sizeof(*v));
}

static void view_list(view_t *v, list_kind_t kind, const char *id, const char *title, const char *sub, const char *art)
{
    view_reset(v);
    v->kind = V_LIST;
    v->serial = ++serials;
    cat_list_init(&v->list, kind, id, NULL);
    snprintf(v->title, sizeof v->title, "%s", title ? title : "");
    snprintf(v->sub, sizeof v->sub, "%s", sub ? sub : "");
    snprintf(v->art, sizeof v->art, "%s", art ? art : "");
    v->search = kind == LIST_SEARCH;
    v->grab = 1;
}

static view_t *top(void)
{
    return stack[depth - 1];
}

static void push(view_t *v)
{
    if (depth <= POOL)
        stack[depth++] = v;
}

static view_t *new_pushed(void)
{
    // The deepest free one; past the pool, the oldest pushed is reused (the stack stays as deep).
    for (int i = 0; i < POOL; i++) {
        int used = 0;
        for (int k = 0; k < depth; k++)
            if (stack[k] == &pushed[i])
                used = 1;
        if (!used)
            return &pushed[i];
    }
    view_t *v = stack[1];
    memmove(stack + 1, stack + 2, (size_t)(depth - 2) * sizeof *stack);
    depth--;
    return v;
}

static void pop(void)
{
    if (depth <= 1)
        return;
    view_t *v = stack[--depth];
    if (v >= pushed && v < pushed + POOL)
        view_reset(v);
    top()->grab = 2;
    ui_new_screen(top()->kind == V_NOW ? N_SIDE + 3 : N_SIDE);
}

static void root_init(section_t s)
{
    view_t *v = &roots[s];
    switch (s) {
    case SEC_SEARCH:
        view_list(v, LIST_SEARCH, NULL, T(T_SEARCH), NULL, NULL);
        break;
    case SEC_ARTISTS:
        view_list(v, LIST_ARTISTS, NULL, T(T_ARTISTS), NULL, NULL);
        break;
    case SEC_ALBUMS:
        view_list(v, LIST_ALBUMS, NULL, T(T_ALBUMS), NULL, NULL);
        break;
    case SEC_SONGS:
        view_list(v, LIST_TRACKS, NULL, T(T_SONGS), NULL, NULL);
        break;
    case SEC_PLAYLISTS:
        view_list(v, LIST_PLAYLISTS, NULL, T(T_PLAYLISTS), NULL, NULL);
        break;
    case SEC_STARRED:
        view_list(v, LIST_STARRED, NULL, T(T_STARTRACKS), NULL, NULL);
        break;
    case SEC_DOWNLOADS:
        view_list(v, LIST_OFFLINE, NULL, T(T_DOWNLOADS), NULL, NULL);
        break;
    case SEC_NOW:
        view_reset(v);
        v->kind = V_NOW;
        v->serial = ++serials;
        break;
    case SEC_ACCOUNT:
        view_reset(v);
        v->kind = V_ACCOUNT;
        v->serial = ++serials;
        break;
    default:
        break;
    }
}

static void open_section(section_t s, int focus_content)
{
    // The views pushed over the last section are dropped.
    for (int i = 0; i < POOL; i++)
        if (pushed[i].serial)
            view_reset(&pushed[i]);
    section = s;
    depth = 0;
    view_t *v = &roots[s];
    if (!v->serial)
        root_init(s);
    push(v);
    ui_new_screen(focus_content ? N_SIDE : (int)s);
    v->grab = focus_content ? (v->list.count ? 2 : 1) : 0;
    if (v->kind == V_NOW && focus_content)
        ui_set_focus(N_SIDE + 3);
    if (v->kind == V_LIST && ((!v->list.loaded && !v->loading) || v->list.kind == LIST_OFFLINE))
        request_load(v);
}

static void say(const char *text)
{
    snprintf(toast, sizeof toast, "%s", text);
    toast_until = ui_time() + 2.5f;
}

void library_open(int start_offline)
{
    for (int i = 0; i < N_SIDE; i++)
        view_reset(&roots[i]);
    for (int i = 0; i < POOL; i++)
        view_reset(&pushed[i]);
    depth = 0;
    offline = 0;
    reconnecting = 0;
    player_set_offline(0);
    if (start_offline) {
        go_offline();
        open_section(SEC_DOWNLOADS, 1);
    } else {
        // Plays heard offline last time, if any.
        player_send_saved_plays();
        open_section(SEC_ALBUMS, 1);
    }
}

void library_close(void)
{
    player_stop();
    art_clear();
    for (int i = 0; i < N_SIDE; i++)
        view_reset(&roots[i]);
    for (int i = 0; i < POOL; i++)
        view_reset(&pushed[i]);
    depth = 0;
}

// ── Drawing helpers.

// `text` cut with "…" to fit `width`.
static void text_fit(int x, int y, uint32_t color, float scale, const char *text, int width)
{
    if (ui_text_width(scale, text) <= width) {
        ui_text(x, y, color, scale, text);
        return;
    }
    char buf[300];
    size_t lo = 0, hi = strlen(text);
    if (hi > 250)
        hi = 250;
    // The longest prefix (whole UTF-8 characters) that fits with the ellipsis.
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        while (mid > 0 && ((unsigned char)text[mid] & 0xC0) == 0x80)
            mid--;
        if (mid <= lo) {
            break;
        }
        memcpy(buf, text, mid);
        memcpy(buf + mid, "\xE2\x80\xA6", 4);
        if (ui_text_width(scale, buf) <= width)
            lo = mid;
        else
            hi = mid - 1;
    }
    while (lo > 0 && ((unsigned char)text[lo] & 0xC0) == 0x80)
        lo--;
    memcpy(buf, text, lo);
    memcpy(buf + lo, "\xE2\x80\xA6", 4);
    ui_text(x, y, color, scale, buf);
}

static void frame_rect(int x, int y, int w, int h, uint32_t c)
{
    ui_rect(x, y, w, 2, c);
    ui_rect(x, y + h - 2, w, 2, c);
    ui_rect(x, y, 2, h, c);
    ui_rect(x + w - 2, y, 2, h, c);
}

// Three bars that move: this one is playing.
static void playing_bars(int x, int y, int playing)
{
    float t = ui_time();
    for (int i = 0; i < 3; i++) {
        int h = playing ? 6 + (int)(8 * (0.5f + 0.5f * sinf(t * (6.0f + i * 1.7f) + i))) : 6;
        ui_rect(x + i * 6, y - h, 4, h, C_ACCENT_2);
    }
}

typedef enum { I_PLAY, I_PAUSE, I_PREV, I_NEXT, I_SHUFFLE, I_REPEAT, I_REPEAT_ONE } icon_t;

static void icon(icon_t k, float cx, float cy, float s, uint32_t c)
{
    switch (k) {
    case I_PLAY:
        ui_triangle(cx - s * 0.45f, cy - s * 0.6f, cx - s * 0.45f, cy + s * 0.6f, cx + s * 0.6f, cy, c);
        break;
    case I_PAUSE:
        ui_rect((int)(cx - s * 0.45f), (int)(cy - s * 0.55f), (int)(s * 0.32f), (int)(s * 1.1f), c);
        ui_rect((int)(cx + s * 0.13f), (int)(cy - s * 0.55f), (int)(s * 0.32f), (int)(s * 1.1f), c);
        break;
    case I_PREV:
        ui_rect((int)(cx - s * 0.6f), (int)(cy - s * 0.5f), (int)(s * 0.18f) + 1, (int)(s * 1.0f), c);
        ui_triangle(cx + s * 0.5f, cy - s * 0.5f, cx + s * 0.5f, cy + s * 0.5f, cx - s * 0.4f, cy, c);
        break;
    case I_NEXT:
        ui_rect((int)(cx + s * 0.42f), (int)(cy - s * 0.5f), (int)(s * 0.18f) + 1, (int)(s * 1.0f), c);
        ui_triangle(cx - s * 0.5f, cy - s * 0.5f, cx - s * 0.5f, cy + s * 0.5f, cx + s * 0.4f, cy, c);
        break;
    case I_SHUFFLE:
        // Two crossing arrows.
        for (int i = 0; i < 2; i++) {
            float y0 = cy + (i ? s * 0.35f : -s * 0.35f), y1 = cy + (i ? -s * 0.35f : s * 0.35f);
            for (float o = -1.2f; o <= 1.2f; o += 0.6f)
                gfx_line(cx - s * 0.6f, y0 + o, cx + s * 0.35f, y1 + o, 1.0f, c);
            ui_triangle(cx + s * 0.3f, y1 - s * 0.22f, cx + s * 0.3f, y1 + s * 0.22f, cx + s * 0.62f, y1, c);
        }
        break;
    case I_REPEAT:
    case I_REPEAT_ONE: {
        // A loop with an arrow.
        int x0 = (int)(cx - s * 0.55f), x1 = (int)(cx + s * 0.55f), y0 = (int)(cy - s * 0.32f), y1 = (int)(cy + s * 0.32f);
        ui_rect(x0, y0, x1 - x0, 2, c);
        ui_rect(x0, y1, x1 - x0, 2, c);
        ui_rect(x0, y0, 2, (int)(s * 0.3f), c);
        ui_rect(x1 - 2, y1 - (int)(s * 0.3f) + 2, 2, (int)(s * 0.3f), c);
        ui_triangle(x1 - s * 0.05f, y0 - s * 0.18f, x1 - s * 0.05f, y0 + s * 0.2f, x1 + s * 0.22f, y0 + 1, c);
        if (k == I_REPEAT_ONE)
            ui_text_centered((int)cx, (int)(cy + s * 0.22f), c, 0.6f, "1");
        break;
    }
    }
}

// A focusable button with an icon. `on`: a toggle that is on.
static int icon_button(int x, int y, int w, int h, icon_t k, int on, int big)
{
    int f, down;
    int act = ui_item(x, y, w, h, 0, -100000, 100000, &f, &down);
    uint32_t fill = down ? RGBA8(110, 78, 220, 255) : f ? C_ACCENT : big ? RGBA8(44, 42, 92, 255) : C_FIELD;
    ui_rect(x, y, w, h, fill);
    if (f && !down)
        frame_rect(x - 3, y - 3, w + 6, h + 6, RGBA8(190, 170, 255, 150));
    icon(k, x + w / 2.0f, y + h / 2.0f, big ? 26 : 20, on || f ? C_TEXT : C_MUTED);
    if (on)
        ui_rect(x + w / 2 - 8, y + h - 7, 16, 3, C_ACCENT_2);
    return act;
}

// ── The list.

static int first_selectable(const rows_t *r, int from, int step)
{
    for (int i = from; i >= 0 && i < r->count; i += step)
        if (!r->selectable || r->selectable(r->ctx, i))
            return i;
    return -1;
}

static int is_selectable(const rows_t *r, int i)
{
    return i >= 0 && i < r->count && (!r->selectable || r->selectable(r->ctx, i));
}

// Draws the list between `top` and `bottom`; the row activated this frame, or -1. *focus_row: the row focused (-1).
static int list_draw(listview_t *lv, const rows_t *r, int x, int top_y, int w, int bottom, int *grab, int *focus_row)
{
    int h = bottom - top_y, count = r->count;
    int f = ui_focus();
    int row_focused = -1;
    // Coming back to the list (*grab), last time's items mean nothing: the remembered row is focused below.
    if (!*grab && f >= lv->first_id && f < lv->first_id + lv->drawn)
        row_focused = lv->rows_of[f - lv->first_id];
    if (row_focused >= count)
        row_focused = -1;
    int old_id = row_focused >= 0 ? f : -1;
    if (row_focused >= 0) {
        if (row_focused != lv->sel)
            lv->velocity = 0;
        lv->sel = row_focused;
    }

    // A finger dragging the list scrolls it; let go, it glides on.
    int tx, ty, sx, sy;
    int touching = ui_touch(&tx, &ty, &sx, &sy);
    float before = lv->scroll;
    if (touching && sx >= x && sx < x + w && sy >= top_y && sy < bottom) {
        if (!lv->dragging && abs(ty - sy) > 14 && abs(ty - sy) > abs(tx - sx)) {
            lv->dragging = 1;
            lv->drag_scroll = lv->scroll + (ty - sy);
        }
        if (lv->dragging) {
            ui_cancel_press();
            lv->scroll = lv->drag_scroll - (ty - sy);
            lv->velocity = lv->scroll - before;
        }
    } else {
        lv->dragging = 0;
        if (fabsf(lv->velocity) > 0.5f) {
            lv->scroll += lv->velocity;
            lv->velocity *= 0.93f;
        } else {
            lv->velocity = 0;
        }
    }
    float max_scroll = count * ROW_H - h > 0 ? (float)(count * ROW_H - h) : 0;
    int moving = lv->dragging || lv->velocity != 0;

    if (*grab && count > 0) {
        int row = *grab == 1 ? first_selectable(r, 0, 1) : lv->sel;
        if (!is_selectable(r, row))
            row = first_selectable(r, row < 0 ? 0 : row, 1);
        if (row >= 0) {
            row_focused = row;
            lv->sel = row;
            if (*grab == 1)
                lv->scroll = 0;
            moving = 0;
            lv->velocity = 0;
        }
        *grab = 0;
    }

    if (row_focused >= 0 && !moving) {
        // Keep the focused row in sight, with a row round it.
        float y = (float)(lv->sel * ROW_H), target = lv->scroll;
        if (y < lv->scroll + ROW_H * 0.5f)
            target = y - ROW_H * 0.5f;
        else if (y + ROW_H > lv->scroll + h - ROW_H * 0.5f)
            target = y + ROW_H * 1.5f - h;
        if (target < 0)
            target = 0;
        if (target > max_scroll)
            target = max_scroll;
        float d = target - lv->scroll;
        lv->scroll = fabsf(d) < 0.8f ? target : lv->scroll + d * 0.35f;
    }
    if (lv->scroll < 0)
        lv->scroll = 0, lv->velocity = 0;
    if (lv->scroll > max_scroll)
        lv->scroll = max_scroll, lv->velocity = 0;

    int vis_first = (int)(lv->scroll / ROW_H), vis_last = (int)((lv->scroll + h - 1) / ROW_H);
    if (vis_last >= count)
        vis_last = count - 1;
    if (moving || row_focused < 0) {
        // Scrolled by a finger (or the focus is elsewhere): the focused row follows what is in sight.
        int full_first = (int)ceilf(lv->scroll / ROW_H), full_last = (int)((lv->scroll + h) / ROW_H) - 1;
        if (full_last >= count)
            full_last = count - 1;
        int s = lv->sel;
        if (s < full_first)
            s = first_selectable(r, full_first, 1);
        else if (s > full_last)
            s = first_selectable(r, full_last, -1);
        if (s >= 0 && is_selectable(r, s)) {
            lv->sel = s;
            if (row_focused >= 0)
                row_focused = s;
        }
    }

    int a = (lv->sel < vis_first ? lv->sel : vis_first) - 6, b = (lv->sel > vis_last ? lv->sel : vis_last) + 8;
    if (a < 0)
        a = 0;
    if (b > count)
        b = count;
    if (b - a > WINDOW)
        b = a + WINDOW;

    int first_id = ui_item_count();
    if (row_focused >= 0) {
        int id = first_id;
        for (int i = a; i < row_focused && i < b; i++)
            if (is_selectable(r, i))
                id++;
        if (old_id >= 0)
            ui_remap_focus(old_id, id);
        else
            ui_set_focus(id);
    }

    gfx_clip(x - 4, top_y, w + 8, bottom - top_y);
    int n = 0, activated = -1;
    *focus_row = -1;
    for (int i = a; i < b; i++) {
        int y = top_y + i * ROW_H - (int)lv->scroll;
        int visible = y + ROW_H > top_y && y < bottom;
        if (!is_selectable(r, i)) {
            if (visible)
                r->draw(r->ctx, i, x, y, w, ROW_H, 0, 0);
            continue;
        }
        int fo, pr;
        if (ui_item(x, y, w, ROW_H - 4, 1, top_y, bottom, &fo, &pr))
            activated = i;
        if (n < WINDOW)
            lv->rows_of[n++] = i;
        if (fo)
            *focus_row = i;
        if (visible)
            r->draw(r->ctx, i, x, y, w, ROW_H, fo, pr);
    }
    gfx_noclip();
    lv->first_id = first_id;
    lv->drawn = n;

    // Where the list stands: a thin bar at the right.
    if (max_scroll > 0) {
        int track_h = bottom - top_y - 8, bar_h = (int)(track_h * (float)h / (count * ROW_H));
        if (bar_h < 24)
            bar_h = 24;
        int by = top_y + 4 + (int)((track_h - bar_h) * lv->scroll / max_scroll);
        ui_rect(x + w + 4, by, 3, bar_h, RGBA8(140, 130, 220, 160));
    }
    return activated;
}

// ── Rows of a library list.

static int list_selectable(void *ctx, int row)
{
    view_t *v = ctx;
    return v->list.rows[row].kind != ROW_HEADER;
}

static void row_back(int x, int y, int w, int h, int fo, int pr)
{
    ui_rect(x, y, w, h - 4, pr ? RGBA8(52, 48, 104, 255) : fo ? C_FIELD_FOCUS : RGBA8(22, 24, 52, 210));
    ui_rect(x, y, 4, h - 4, fo ? C_ACCENT : RGBA8(56, 58, 96, 255));
    if (fo && !pr)
        frame_rect(x - 3, y - 3, w + 6, h + 2, RGBA8(190, 170, 255, 150));
}

static void draw_list_row(void *ctx, int i, int x, int y, int w, int h, int fo, int pr)
{
    view_t *v = ctx;
    const cat_row_t *r = &v->list.rows[i];
    if (r->kind == ROW_HEADER) {
        ui_text(x + 6, y + h - 16, C_ACCENT_2, 0.9f, r->title);
        ui_rect(x + 6, y + h - 9, w - 12, 1, RGBA8(73, 211, 255, 90));
        return;
    }
    row_back(x, y, w, h, fo, pr);
    const cat_track_t *t = r->kind == ROW_TRACK && r->track >= 0 ? &v->list.tracks[r->track] : NULL;
    int this_one = t && now.has && !strcmp(now.track.id, t->id);
    int tx;
    int right = x + w - 16;
    if (t && v->list.kind == LIST_ALBUM_TRACKS) {
        char n[16];
        snprintf(n, sizeof n, "%d", t->number);
        if (this_one)
            playing_bars(x + 20, y + 36, now.playing);
        else
            ui_text_centered(x + 28, y + 34, C_MUTED, 0.9f, t->number ? n : "·");
        tx = x + 58;
    } else if (r->kind == ROW_ARTIST) {
        // An initial in a circle.
        gfx_circle(x + 31, y + h / 2 - 2, 21, RGBA8(52, 46, 110, 255));
        char ini[8] = { 0 };
        size_t k = 1;
        while (r->title[k] && ((unsigned char)r->title[k] & 0xC0) == 0x80 && k < 4)
            k++;
        memcpy(ini, r->title, k);
        ui_text_centered(x + 31, y + h / 2 + 6, C_TEXT, 1.0f, ini);
        tx = x + 64;
    } else {
        ui_picture(art_get(r->art, 64), x + 8, y + 5, h - 14, h - 14);
        tx = x + h + 6;
    }
    int on_card = t && offline_has(t->id);
    if (t) {
        char d[16];
        cat_duration(t->duration_ms, d, sizeof d);
        int dw = ui_text_width(0.8f, d);
        ui_text(right - dw, y + 34, C_MUTED, 0.8f, d);
        right -= dw + 14;
        if (on_card) {
            // On the card: an arrow down onto a line.
            float ax = right - 8, ay = y + 22;
            ui_rect((int)ax - 2, (int)ay, 4, 8, C_ACCENT_2);
            ui_triangle(ax - 7, ay + 8, ax + 7, ay + 8, ax, ay + 15, C_ACCENT_2);
            ui_rect((int)ax - 8, (int)ay + 18, 16, 2, C_ACCENT_2);
            right -= 26;
        }
        if (this_one && v->list.kind != LIST_ALBUM_TRACKS) {
            playing_bars(right - 18, y + 36, now.playing);
            right -= 28;
        }
    } else {
        // Opens a list: a chevron.
        ui_triangle(right - 8, y + h / 2 - 9, right - 8, y + h / 2 + 7, right, y + h / 2 - 1, fo ? C_TEXT : RGBA8(110, 112, 160, 255));
        right -= 22;
    }
    if (fo)
        ui_glyph(right - 12, y + h / 2 - 2, 11, ui_accept_glyph()), right -= 30;
    int has_sub = r->sub[0] != 0;
    uint32_t title_c = this_one ? C_ACCENT_2 : (offline && t && !on_card) ? RGBA8(110, 112, 150, 255) : C_TEXT;
    text_fit(tx, has_sub ? y + 24 : y + 34, title_c, 0.95f, r->title, right - tx);
    if (has_sub)
        text_fit(tx, y + 45, C_MUTED, 0.75f, r->sub, right - tx);
}

// ── Screens.

static void spinner_line(int x, int y, const char *text)
{
    ui_spinner(x + 12, y - 6, 9);
    ui_text(x + 34, y, C_MUTED, 0.9f, text);
}

static void play_list(view_t *v, int row, int shuffle)
{
    if (!v->list.ntracks)
        return;
    int start = row >= 0 && v->list.rows[row].track >= 0 ? v->list.rows[row].track : shuffle ? -1 : 0;
    if (!offline) {
        player_play(v->list.tracks, v->list.ntracks, start, shuffle);
        return;
    }
    cat_track_t *here = malloc((size_t)v->list.ntracks * sizeof *here);
    if (!here)
        return;
    int n = 0, at = shuffle && start < 0 ? -1 : 0;
    for (int i = 0; i < v->list.ntracks; i++) {
        if (!offline_has(v->list.tracks[i].id))
            continue;
        if (i == start)
            at = n;
        here[n++] = v->list.tracks[i];
    }
    if (n)
        player_play(here, n, at, shuffle);
    else
        say(T(T_OFFLINE_HINT));
    free(here);
}

static void open_row(view_t *v, int row)
{
    const cat_row_t *r = &v->list.rows[row];
    view_t *n;
    if (v->list.kind == LIST_OFFLINE) {
        // A downloaded collection: its songs from the card.
        n = new_pushed();
        view_list(n, LIST_OFFLINE_TRACKS, r->id, r->title, NULL, r->art);
        push(n);
        request_load(n);
        ui_new_screen(N_SIDE);
        return;
    }
    switch (r->kind) {
    case ROW_ARTIST:
        n = new_pushed();
        view_list(n, LIST_ALBUMS, r->id, r->title, T(T_ALBUMS), NULL);
        push(n);
        request_load(n);
        ui_new_screen(N_SIDE);
        break;
    case ROW_ALBUM:
        n = new_pushed();
        view_list(n, LIST_ALBUM_TRACKS, r->id, r->title, r->sub, r->art);
        push(n);
        request_load(n);
        ui_new_screen(N_SIDE);
        break;
    case ROW_PLAYLIST:
        n = new_pushed();
        view_list(n, LIST_PLAYLIST, r->id, r->title, r->sub, r->art);
        push(n);
        request_load(n);
        ui_new_screen(N_SIDE);
        break;
    case ROW_TRACK:
        if (v->list.kind == LIST_SEARCH) {
            // From a search: that song, then the other songs found.
            player_play(v->list.tracks, v->list.ntracks, r->track, 0);
        } else {
            play_list(v, row, 0);
        }
        break;
    default:
        break;
    }
}

static int list_has_tracks(const view_t *v)
{
    return v->list.kind == LIST_ALBUM_TRACKS || v->list.kind == LIST_PLAYLIST || v->list.kind == LIST_STARRED || v->list.kind == LIST_TRACKS ||
           v->list.kind == LIST_OFFLINE_TRACKS;
}

// What can be downloaded as a whole: albums, playlists, StarTracks. Its id in the Downloads ("starred" for StarTracks).
static const char *download_id(const view_t *v)
{
    if (v->list.kind == LIST_ALBUM_TRACKS || v->list.kind == LIST_PLAYLIST)
        return v->list.id;
    return v->list.kind == LIST_STARRED ? "starred" : NULL;
}

static void start_download(view_t *v, const char *did)
{
    const char *kind = v->list.kind == LIST_ALBUM_TRACKS ? "album" : v->list.kind == LIST_PLAYLIST ? "playlist" : "starred";
    offline_download(kind, did, v->title, v->sub, v->art, v->list.tracks, v->list.ntracks);
    char m[200];
    snprintf(m, sizeof m, T(T_DOWNLOADING), 0, v->list.ntracks);
    say(m);
}

// Whether R2 downloads what this screen lists (not downloaded yet).
static int can_download(const view_t *v)
{
    const char *did = v->kind == V_LIST && !offline && v->list.ntracks ? download_id(v) : NULL;
    int done, total, failed;
    return did && offline_state(did, &done, &total, &failed) == 0;
}

// The header's buttons, from the right: [download] shuffle play. Returns where they begin (the title stops there).
static int list_buttons(view_t *v)
{
    int x = MAIN_X + MAIN_W;
    if (!list_has_tracks(v) || !v->list.ntracks)
        return x;
    const char *did = download_id(v);
    if (did && !offline) {
        int done, total, failed;
        int state = offline_state(did, &done, &total, &failed);
        char label[40];
        if (state == 1)
            snprintf(label, sizeof label, "%d / %d", done, total);
        else
            snprintf(label, sizeof label, "%s", T(state == 2 ? T_REMOVE_DOWNLOAD : T_DOWNLOAD));
        x -= 170;
        if (ui_button(x, 78, 170, 44, label)) {
            if (state == 2) {
                offline_remove(did);
            } else if (state == 0) {
                start_download(v, did);
            }
        }
        x -= 10;
    } else if (v->list.kind == LIST_OFFLINE_TRACKS && strcmp(v->list.id, "*") != 0) {
        x -= 170;
        if (ui_button(x, 78, 170, 44, T(T_REMOVE_DOWNLOAD))) {
            offline_remove(v->list.id);
            pop();
            return MAIN_X + MAIN_W;
        }
        x -= 10;
    }
    x -= 130;
    if (ui_button(x, 78, 130, 44, T(T_SHUFFLE)))
        play_list(v, -1, 1);
    x -= 130;
    if (ui_button(x, 78, 120, 44, T(T_PLAY)))
        play_list(v, -1, 0);
    return x;
}

static int focused_track_row = -1;

static void screen_list(view_t *v)
{
    // The title, and what it holds.
    int tx = MAIN_X;
    if (v->art[0] && v->list.kind != LIST_SEARCH) {
        ui_picture(art_get(v->art, 128), MAIN_X, 70, 56, 56);
        tx = MAIN_X + 68;
    }
    // The buttons first (their ids stay the same whatever the title), the title in the room left.
    int buttons_x = list_buttons(v);
    if (top() != v)
        return;
    int title_w = buttons_x - tx - 14;
    text_fit(tx, 100, C_TEXT, 1.25f, v->title, title_w);
    char sub[200];
    if (v->sub[0])
        snprintf(sub, sizeof sub, "%s", v->sub);
    else if (v->list.kind == LIST_OFFLINE) {
        long long bytes;
        int n = offline_count(&bytes);
        char size[32];
        if (bytes >= 1024ll * 1024 * 1024)
            snprintf(size, sizeof size, "%.1f GB", bytes / (1024.0 * 1024 * 1024));
        else
            snprintf(size, sizeof size, "%d MB", (int)(bytes / (1024 * 1024)));
        snprintf(sub, sizeof sub, T(T_STORAGE), n, size);
    } else if (v->list.total >= 0 && v->list.kind == LIST_ALBUMS)
        snprintf(sub, sizeof sub, T(T_N_ALBUMS), v->list.total);
    else if (v->list.total >= 0 && v->list.kind == LIST_ARTISTS)
        snprintf(sub, sizeof sub, T(T_N_ARTISTS), v->list.total);
    else if (v->list.total >= 0 && v->list.kind != LIST_ALBUM_TRACKS)
        snprintf(sub, sizeof sub, T(T_N_TRACKS), v->list.total);
    else
        sub[0] = 0;
    if (v->list.kind == LIST_ALBUM_TRACKS && v->list.ntracks) {
        int ms = 0;
        for (int i = 0; i < v->list.ntracks; i++)
            ms += v->list.tracks[i].duration_ms;
        char d[16];
        cat_duration(ms, d, sizeof d);
        size_t k = strlen(sub);
        char n[64];
        snprintf(n, sizeof n, T(T_N_TRACKS), v->list.ntracks);
        snprintf(sub + k, sizeof sub - k, "%s%s  ·  %s", k ? "  ·  " : "", n, d);
    }
    text_fit(tx, 124, C_MUTED, 0.8f, sub, title_w);

    int list_top = LIST_TOP;
    if (v->search) {
        if (ui_field(MAIN_X, 72, MAIN_W, T(T_SEARCH_FIELD), v->list.query, T(T_SEARCH_PLACEHOLDER), 0)) {
            if (ime_open(T(T_SEARCH), v->list.query, IME_TEXT, 120))
                v->grab = 0;
        }
        list_top = LIST_TOP + 4;
    }

    rows_t rows = { v->list.count, list_selectable, draw_list_row, v };
    int focus_row;
    int act = list_draw(&v->lv, &rows, MAIN_X, list_top, MAIN_W - 8, LIST_BOTTOM, &v->grab, &focus_row);
    focused_track_row = focus_row >= 0 && v->list.rows[focus_row].kind == ROW_TRACK ? focus_row : -1;
    if (act >= 0)
        open_row(v, act);

    if (!v->list.count) {
        int y = list_top + 40;
        if (v->list.kind == LIST_OFFLINE) {
            ui_text_wrapped(MAIN_X, y, MAIN_W - 40, C_MUTED, 0.9f, T(T_NO_DOWNLOADS));
        } else if (offline && !v->list.loaded) {
            ui_text_wrapped(MAIN_X, y, MAIN_W - 40, C_MUTED, 0.9f, T(T_OFFLINE_HINT));
            if (ui_button(MAIN_X, y + 50, 240, 48, T(T_SEE_DOWNLOADS)))
                open_section(SEC_DOWNLOADS, 1);
        } else if (v->loading)
            spinner_line(MAIN_X, y, T(T_LOADING));
        else if (v->failed) {
            char m[240];
            snprintf(m, sizeof m, T(T_LOAD_FAILED), v->err);
            ui_text_wrapped(MAIN_X, y, MAIN_W, C_ERROR, 0.9f, m);
            if (ui_button(MAIN_X, y + 30, 200, 48, T(T_RETRY)))
                request_load(v);
        } else if (v->search && !v->list.query[0]) {
            ui_text(MAIN_X, y, C_MUTED, 0.9f, T(T_SEARCH_PLACEHOLDER));
        } else if (v->search && v->list.loaded) {
            char m[200];
            snprintf(m, sizeof m, T(T_NO_RESULTS), v->list.query);
            ui_text(MAIN_X, y, C_MUTED, 0.9f, m);
        } else if (v->list.loaded) {
            ui_text(MAIN_X, y, C_MUTED, 0.9f, T(T_NOTHING_HERE));
        }
    } else {
        // More as the end comes near.
        if (v->list.next[0] && !v->loading && v->lv.sel >= v->list.count - 20)
            request_load(v);
        if (v->loading)
            ui_spinner(MAIN_X + MAIN_W - 20, TITLE_Y + 16, 8);
        else if (v->failed && v->list.next[0] && ui_button(MAIN_X + MAIN_W - 160, LIST_BOTTOM - 48, 150, 44, T(T_RETRY)))
            request_load(v);
    }
}

static int now_progress_id = -1;

static void screen_now(void)
{
    if (!now.has) {
        ui_text(MAIN_X, 100, C_TEXT, 1.25f, T(T_NOW_PLAYING));
        ui_text_wrapped(MAIN_X, 160, MAIN_W - 40, C_MUTED, 0.95f, T(T_NOTHING_PLAYING));
        now_progress_id = -1;
        if (ui_button(MAIN_X, 200, 260, 52, T(offline ? T_DOWNLOADS : T_ALBUMS)))
            open_section(offline ? SEC_DOWNLOADS : SEC_ALBUMS, 1);
        return;
    }
    const cat_track_t *t = &now.track;
    int ax = MAIN_X + 4, ay = 78, as = 250;
    gfx_texture *art = art_get(t->art, 256);
    ui_rect(ax - 2, ay - 2, as + 4, as + 4, RGBA8(60, 50, 130, 120));
    ui_picture(art, ax, ay, as, as);

    int x = ax + as + 28, w = MAIN_X + MAIN_W - x;
    char line[200];
    snprintf(line, sizeof line, T(T_TRACK_OF), now.index + 1, now.count);
    ui_text(x, 96, C_MUTED, 0.75f, line);
    int y = 132;
    text_fit(x, y, C_TEXT, 1.35f, t->title, w);
    text_fit(x, y + 34, C_ACCENT_2, 1.0f, t->artist, w);
    text_fit(x, y + 62, C_MUTED, 0.9f, t->album, w);
    if (now.local)
        snprintf(line, sizeof line, T(T_SAVED_FILE), now.format);
    else if (now.converted)
        snprintf(line, sizeof line, "%s", T(T_CONVERTED));
    else
        snprintf(line, sizeof line, T(T_ORIGINAL), now.format, t->sample_rate / 1000, t->sample_rate % 1000 / 100);
    text_fit(x, y + 90, RGBA8(120, 124, 170, 255), 0.7f, line, w);

    // The progress: focusable (← → seek 10 s), a finger seeks where it lets go.
    int px = x, py = 252, pw = w, ph = 26;
    now_progress_id = ui_item_count();
    int fo, pr;
    ui_item(px, py, pw, ph, 0, -100000, 100000, &fo, &pr);
    int dur = now.duration_ms > 0 ? now.duration_ms : 1;
    int position = now.position_ms;
    int tx, ty, sx, sy;
    int dragging = ui_touch(&tx, &ty, &sx, &sy) && sx >= px && sx < px + pw && sy >= py - 10 && sy < py + ph + 10;
    if (dragging) {
        int p = (int)((long long)(tx - px) * dur / pw);
        position = p < 0 ? 0 : p > dur ? dur : p;
    }
    int rx, ry;
    if (ui_released(&rx, &ry) && sx >= px && sx < px + pw && sy >= py - 10 && sy < py + ph + 10) {
        int p = (int)((long long)(rx - px) * dur / pw);
        player_seek(p < 0 ? 0 : p > dur ? dur : p);
        position = p;
    }
    if (fo) {
        if (ui_pressed(BTN_LEFT))
            player_seek_by(-10000);
        if (ui_pressed(BTN_RIGHT))
            player_seek_by(10000);
        frame_rect(px - 4, py - 4, pw + 8, ph + 8, RGBA8(73, 211, 255, 130));
    }
    int filled = (int)((long long)pw * (position < 0 ? 0 : position > dur ? dur : position) / dur);
    ui_rect(px, py + ph / 2 - 3, pw, 6, RGBA8(48, 50, 92, 255));
    ui_rect(px, py + ph / 2 - 3, filled, 6, fo ? C_ACCENT_2 : C_ACCENT);
    gfx_circle((float)(px + filled), (float)(py + ph / 2), fo || dragging ? 9.0f : 7.0f, C_TEXT);
    char a[16], b[16];
    cat_duration(position, a, sizeof a);
    cat_duration(now.duration_ms, b, sizeof b);
    ui_text(px, py + ph + 22, C_MUTED, 0.8f, a);
    ui_text(px + pw - ui_text_width(0.8f, b), py + ph + 22, C_MUTED, 0.8f, b);
    if (now.buffering)
        ui_text_centered(px + pw / 2, py + ph + 22, C_MUTED, 0.75f, T(T_BUFFERING));

    // The controls.
    int cy = 324, bw = 72, bh = 60, gap = 14;
    int total = 5 * bw + 4 * gap + 24;
    int cx = x + (w - total) / 2;
    if (cx < x)
        cx = x;
    if (icon_button(cx, cy + 4, bw, bh - 8, I_SHUFFLE, now.shuffle, 0))
        player_set_shuffle(!now.shuffle);
    cx += bw + gap;
    if (icon_button(cx, cy, bw, bh, I_PREV, 0, 0))
        player_prev();
    cx += bw + gap;
    if (icon_button(cx, cy - 6, bw + 24, bh + 12, now.playing ? I_PAUSE : I_PLAY, 0, 1))
        player_toggle();
    cx += bw + 24 + gap;
    if (icon_button(cx, cy, bw, bh, I_NEXT, 0, 0))
        player_next();
    cx += bw + gap;
    if (icon_button(cx, cy + 4, bw, bh - 8, now.repeat == REPEAT_ONE ? I_REPEAT_ONE : I_REPEAT, now.repeat != REPEAT_OFF, 0))
        player_cycle_repeat();

    if (ui_button(ax, 352, 120, 44, T(T_QUEUE))) {
        view_t *q = new_pushed();
        view_reset(q);
        q->kind = V_QUEUE;
        q->serial = ++serials;
        q->lv.sel = now.index;
        q->grab = 2;
        push(q);
        ui_new_screen(N_SIDE);
    }
    if (ui_button(ax + 130, 352, 120, 44, T(T_PROVIZ)))
        wants_show = 1;
    if (ui_button(ax, 406, 250, 44, T(T_SCREEN_OFF)) && 0)
        screen_off = 1;
    if (now.error[0]) {
        char m[240];
        snprintf(m, sizeof m, T(T_CANT_PLAY), now.error);
        text_fit(ax, 430, C_ERROR, 0.8f, m, MAIN_W - 8);
    }
}

static int queue_selectable(void *ctx, int row)
{
    (void)ctx, (void)row;
    return 1;
}

static void draw_queue_row(void *ctx, int i, int x, int y, int w, int h, int fo, int pr)
{
    (void)ctx;
    cat_track_t t;
    if (!player_queue(i, 1, &t))
        return;
    row_back(x, y, w, h, fo, pr);
    int this_one = i == now.index;
    if (this_one)
        playing_bars(x + 20, y + 36, now.playing);
    else {
        char n[16];
        snprintf(n, sizeof n, "%d", i + 1);
        ui_text_centered(x + 28, y + 34, i < now.index ? RGBA8(100, 102, 140, 255) : C_MUTED, 0.8f, n);
    }
    ui_picture(art_get(t.art, 64), x + 52, y + 5, h - 14, h - 14);
    int tx = x + 52 + h - 4, right = x + w - 16;
    char d[16];
    cat_duration(t.duration_ms, d, sizeof d);
    int dw = ui_text_width(0.8f, d);
    ui_text(right - dw, y + 34, C_MUTED, 0.8f, d);
    right -= dw + 14;
    if (fo)
        ui_glyph(right - 12, y + h / 2 - 2, 11, ui_accept_glyph()), right -= 30;
    text_fit(tx, y + 24, this_one ? C_ACCENT_2 : C_TEXT, 0.95f, t.title, right - tx);
    text_fit(tx, y + 45, C_MUTED, 0.75f, t.artist, right - tx);
}

static void screen_queue(view_t *v)
{
    ui_text(MAIN_X, 100, C_TEXT, 1.25f, T(T_QUEUE));
    char sub[80];
    snprintf(sub, sizeof sub, T(T_N_TRACKS), now.count);
    ui_text(MAIN_X, 124, C_MUTED, 0.8f, sub);
    rows_t rows = { now.count, queue_selectable, draw_queue_row, NULL };
    int focus_row;
    int act = list_draw(&v->lv, &rows, MAIN_X, LIST_TOP, MAIN_W - 8, LIST_BOTTOM, &v->grab, &focus_row);
    if (act >= 0)
        player_jump(act);
    focused_track_row = -1;
}

static void screen_account(void)
{
    arc_server_t s;
    arc_session_t me;
    arc_auth_get(&s, &me);
    ui_text(MAIN_X, 100, C_TEXT, 1.25f, T(T_ACCOUNT));
    char line[300];
    snprintf(line, sizeof line, T(T_SIGNED_IN_AS), me.display_name[0] ? me.display_name : me.user_name);
    ui_text(MAIN_X, 160, C_TEXT, 1.1f, line);
    snprintf(line, sizeof line, T(T_ON_SERVER), s.name[0] ? s.name : s.base);
    ui_text(MAIN_X, 192, C_MUTED, 0.9f, line);
    snprintf(line, sizeof line, "%s", s.base);
    ui_text(MAIN_X, 218, RGBA8(120, 124, 170, 255), 0.8f, line);
    if (s.version[0]) {
        snprintf(line, sizeof line, T(T_SERVER_VERSION), s.version);
        ui_text(MAIN_X, 242, RGBA8(120, 124, 170, 255), 0.8f, line);
    }
    if (ui_button(MAIN_X, 280, 260, 52, T(T_SIGN_OUT)))
        wants_sign_out = 1;
#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif
    snprintf(line, sizeof line, T(T_ABOUT), APP_VERSION);
    ui_text(MAIN_X, 460, RGBA8(110, 112, 150, 255), 0.75f, line);
}

// The side bar: the sections.
static void sidebar(void)
{
    for (int i = 0; i < N_SIDE; i++) {
        int y = SIDE_Y + i * SIDE_STEP;
        int fo, pr;
        int act = ui_item(SIDE_X, y, SIDE_W, SIDE_H, 0, -100000, 100000, &fo, &pr);
        int current = (section_t)i == section;
        uint32_t fill = pr ? RGBA8(110, 78, 220, 255) : fo ? C_ACCENT : current ? RGBA8(40, 38, 84, 255) : RGBA8(0, 0, 0, 0);
        if (fill)
            ui_rect(SIDE_X, y, SIDE_W, SIDE_H, fill);
        if (current)
            ui_rect(SIDE_X, y + 8, 3, SIDE_H - 16, C_ACCENT_2);
        if (fo && !pr)
            frame_rect(SIDE_X - 3, y - 3, SIDE_W + 6, SIDE_H + 6, RGBA8(190, 170, 255, 150));
        uint32_t c = fo || current ? C_TEXT : C_MUTED;
        ui_text(SIDE_X + 16, y + 25, c, 0.9f, T(SECTION_NAMES[i]));
        if (i == SEC_NOW && now.has)
            playing_bars(SIDE_X + SIDE_W - 28, y + 26, now.playing);
        if (act) {
            if (i == SEC_PROVIZ)
                wants_show = 1;
            else
                open_section((section_t)i, 1);
            if (i == SEC_SEARCH && !roots[SEC_SEARCH].list.query[0] && ime_open(T(T_SEARCH), "", IME_TEXT, 120))
                roots[SEC_SEARCH].grab = 0;
        }
    }
}

// Along the bottom: the track playing (tap: now playing) and what the buttons do.
static void bottom_bar(void)
{
    view_t *v = top();
    glyph_t g[5];
    const char *l[5];
    int n = 0;
    if (depth > 1 || ui_focus() >= N_SIDE)
        g[n] = ui_back_glyph(), l[n++] = T(T_BACK);
    if (now.has)
        g[n] = G_TRIANGLE, l[n++] = T(T_PLAY_PAUSE);
    if (focused_track_row >= 0)
        g[n] = G_SQUARE, l[n++] = T(T_PLAY_NEXT);
    else if (v->kind != V_NOW && now.has)
        g[n] = G_START, l[n++] = T(T_NOW_PLAYING);
    else if (v->kind == V_NOW && now.has)
        g[n] = G_L, l[n++] = T(T_PREV_NEXT);
    if (can_download(v))
        g[n] = G_ZR, l[n++] = T(T_DOWNLOAD);
    int width = 24;
    for (int i = 0; i < n; i++)
        width += ui_text_width(0.85f, l[i]) + ui_glyph_width(11, g[i]) + 34;
    int tapped = ui_hints(g, l, n);
    if (tapped >= 0) {
        if (g[tapped] == ui_back_glyph()) {
            if (depth > 1)
                pop();
            else
                ui_set_focus((int)section);
        }
        else if (g[tapped] == G_TRIANGLE)
            player_toggle();
        else if (g[tapped] == G_SQUARE && focused_track_row >= 0 && v->kind == V_LIST) {
            const cat_row_t *r = &v->list.rows[focused_track_row];
            player_add(&v->list.tracks[r->track], 1, 1);
            char m[200];
            snprintf(m, sizeof m, T(T_PLAYS_NEXT), r->title);
            say(m);
        } else if (g[tapped] == G_START) {
            back_section = section;
            open_section(SEC_NOW, 1);
        }
        else if (g[tapped] == G_L)
            player_next();
        else if (g[tapped] == G_ZR && can_download(v))
            start_download(v, download_id(v));
    }

    if (!now.has)
        return;
    int x = SIDE_X, w = UI_W - width - x - 8;
    if (w < 160)
        return;
    int dur = now.duration_ms > 0 ? now.duration_ms : 1;
    int pos = now.position_ms < 0 ? 0 : now.position_ms > dur ? dur : now.position_ms;
    ui_rect(x, BAR_Y + 1, w, 2, RGBA8(48, 50, 92, 255));
    ui_rect(x, BAR_Y + 1, (int)((long long)w * pos / dur), 2, C_ACCENT_2);
    ui_picture(art_get(now.track.art, 64), x, BAR_Y + 8, 38, 38);
    if (!now.playing)
        icon(I_PAUSE, x + 19, BAR_Y + 27, 14, RGBA8(255, 255, 255, 200));
    text_fit(x + 48, BAR_Y + 24, C_TEXT, 0.8f, now.track.title, w - 52);
    text_fit(x + 48, BAR_Y + 44, C_MUTED, 0.7f, now.track.artist, w - 52);
    if (ui_tapped(x, BAR_Y, w, 52) && v->kind != V_NOW) {
        back_section = section;
        open_section(SEC_NOW, 1);
    }
}

static void header(void)
{
    ui_rect(SIDE_X + 4, 26, 5, 24, C_ACCENT);
    ui_text(SIDE_X + 18, 46, C_TEXT, 1.0f, T(T_APP_TITLE));
    int x = UI_W - 16;
    if (offline) {
        // Tapped: the server is tried at once.
        const char *t = T(T_OFFLINE);
        int w = ui_text_width(0.8f, t) + 28;
        x -= w;
        ui_rect(x, 24, w, 30, RGBA8(110, 44, 64, 230));
        if (reconnecting)
            ui_spinner(x + 12, 39, 5);
        else
            gfx_circle((float)(x + 12), 39.0f, 4.0f, C_ERROR);
        ui_text(x + 22, 45, C_TEXT, 0.8f, t);
        if (ui_tapped(x, 20, w, 40))
            reconnect_at = 0;
        x -= 12;
    }
    char title[128], line[200];
    int full = 0;
    int waiting = offline_activity(title, sizeof title, &full);
    if (full)
        snprintf(line, sizeof line, "%s", T(T_CARD_FULL));
    else if (waiting && !offline)
        snprintf(line, sizeof line, T(T_NOW_DOWNLOADING), title, waiting);
    else
        line[0] = 0;
    if (line[0]) {
        int w = x - (SIDE_X + 230);
        int tw = ui_text_width(0.75f, line);
        if (tw > w)
            tw = w;
        text_fit(x - tw, 44, full ? C_ERROR : C_MUTED, 0.75f, line, w);
    }
}

// The screen off: nothing drawn; △ L R still work, any other button or a touch turns it back on.
// The GamePad's screen off: the TV goes on (ui_end_frame draws it), the GamePad shows nothing.
static lib_out_t dark_frame(void)
{
    ui_begin_frame();
    player_get(&now);
    if (ui_pressed(BTN_X))
        player_toggle();
    else if (ui_pressed(BTN_L))
        player_prev();
    else if (ui_pressed(BTN_R))
        player_next();
    else if (ui_touching() || ui_pressed(BTN_A | BTN_B | BTN_Y | BTN_PLUS | BTN_MINUS |
                                            BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT)) {
        screen_off = 0;
        // What woke it doesn't act on the screen.
        ui_new_screen(N_SIDE + 3);
    }
    ui_end_frame();
    return arc_auth_ended() ? LIB_SESSION_ENDED : LIB_STAY;
}

lib_out_t library_frame(void)
{
    if (screen_off)
        return dark_frame();
    view_t *v = top();
    // The progress bar focused: ← → seek instead of moving the focus.
    if (v->kind == V_NOW && now_progress_id >= 0 && ui_focus() == now_progress_id)
        ui_keep_dirs(BTN_LEFT | BTN_RIGHT);
    ui_begin_frame();
    art_frame();
    poll_load();
    poll_reconnect();
    player_get(&now);
    // A Downloads list changes as songs come in.
    if (v->kind == V_LIST && (v->list.kind == LIST_OFFLINE || v->list.kind == LIST_OFFLINE_TRACKS) && v->built != offline_version())
        rebuild_offline(v);
    wants_show = 0;
    wants_sign_out = 0;

    // The search typed.
    char typed[200];
    ime_state_t ime = ime_poll(typed, sizeof typed);
    if (ime == IME_DONE && section == SEC_SEARCH) {
        view_t *s = &roots[SEC_SEARCH];
        if (strcmp(typed, s->list.query) != 0 || !s->list.loaded) {
            cat_list_free(&s->list);
            cat_list_init(&s->list, LIST_SEARCH, NULL, typed);
            s->gen++;
            s->loading = 0;
            memset(&s->lv, 0, sizeof s->lv);
            s->grab = 1;
            // A search still running for the last words: its answer is dropped (gen), this one asked after it.
            request_load(s);
        }
    }

    // The buttons that work everywhere.
    if (ui_pressed(BTN_X) && now.has)
        player_toggle();
    if (ui_pressed(BTN_L))
        player_prev();
    if (ui_pressed(BTN_R))
        player_next();
    if (ui_pressed(BTN_MINUS))
        wants_show = 1;
    if (ui_pressed(BTN_PLUS)) {
        if (v->kind == V_NOW) {
            open_section(back_section, 1);
        } else {
            back_section = section == SEC_NOW ? SEC_ALBUMS : section;
            open_section(SEC_NOW, 1);
        }
    }
    if (ui_back()) {
        if (depth > 1)
            pop();
        else if (ui_focus() >= N_SIDE)
            ui_set_focus((int)section);
    }
    v = top();

    ui_background();
    header();
    sidebar();
    focused_track_row = -1;
    switch (v->kind) {
    case V_LIST:
        screen_list(v);
        break;
    case V_NOW:
        screen_now();
        break;
    case V_QUEUE:
        screen_queue(v);
        break;
    case V_ACCOUNT:
        screen_account();
        break;
    }
    if (ui_pressed(BTN_ZR) && can_download(top()))
        start_download(top(), download_id(top()));
    // □ on a song: plays next.
    if (ui_pressed(BTN_Y) && focused_track_row >= 0 && top()->kind == V_LIST) {
        view_t *t = top();
        const cat_row_t *r = &t->list.rows[focused_track_row];
        player_add(&t->list.tracks[r->track], 1, 1);
        char m[200];
        snprintf(m, sizeof m, T(T_PLAYS_NEXT), r->title);
        say(m);
    }
    bottom_bar();
    if (toast[0] && ui_time() < toast_until) {
        int tw = ui_text_width(0.85f, toast);
        int x = UI_W - tw - 40, y = BAR_Y - 54;
        ui_rect(x - 14, y, tw + 28, 40, RGBA8(40, 36, 90, 235));
        ui_rect(x - 14, y, 3, 40, C_ACCENT_2);
        ui_text(x, y + 27, C_TEXT, 0.85f, toast);
    }
    ui_end_frame();

    if (arc_auth_ended())
        return LIB_SESSION_ENDED;
    if (wants_sign_out)
        return LIB_SIGN_OUT;
    if (wants_show)
        return LIB_OPEN_SHOW;
    return LIB_STAY;
}

void library_command(const char *cmd, const char *arg)
{
    if (!strcmp(cmd, "album") || !strcmp(cmd, "playlist")) {
        view_t *n = new_pushed();
        view_list(n, !strcmp(cmd, "album") ? LIST_ALBUM_TRACKS : LIST_PLAYLIST, arg, arg, NULL, NULL);
        push(n);
        request_load(n);
        ui_new_screen(N_SIDE);
    } else if (!strcmp(cmd, "search")) {
        open_section(SEC_SEARCH, 1);
        view_t *s = &roots[SEC_SEARCH];
        cat_list_free(&s->list);
        cat_list_init(&s->list, LIST_SEARCH, NULL, arg);
        s->gen++;
        s->grab = 1;
        request_load(s);
    } else if (!strcmp(cmd, "play")) {
        // The list on screen from its start (its Play button).
        if (depth)
            play_list(top(), -1, 0);
    } else if (!strcmp(cmd, "section")) {
        open_section((section_t)atoi(arg), 1);
    } else if (!strcmp(cmd, "offline")) {
        // As if the server went away (it is tried again after `arg` seconds).
        go_offline();
        reconnect_at = ui_time() + (float)atof(arg);
    }
}

void library_state(char *out, int size)
{
    view_t *v = depth ? top() : NULL;
    static const char *kinds[] = { "list", "now", "queue", "account" };
    long long bytes;
    int saved = offline_count(&bytes);
    char title[128];
    int full;
    int waiting = offline_activity(title, sizeof title, &full);
    int n = snprintf(out, (size_t)size, "offline=%d saved=%d (%lld bytes) downloading=%d%s | ", offline, saved, bytes, waiting, full ? " card-full" : "");
    out += n;
    size -= n;
    snprintf(out, (size_t)size, "section=%d view=%s title=\"%s\" rows=%d loading=%d failed=%d sel=%d focus=%d | player has=%d playing=%d "
                                "buffering=%d %d/%d ms track=\"%s\" by \"%s\" (%s %d Hz%s%s) %d of %d error=\"%s\"",
             (int)section, v ? kinds[v->kind] : "-", v ? v->title : "", v ? v->list.count : 0, v ? v->loading : 0, v ? v->failed : 0,
             v ? v->lv.sel : -1, ui_focus(), now.has, now.playing, now.buffering, now.position_ms, now.duration_ms, now.track.title,
             now.track.artist, now.track.format, now.track.sample_rate, now.converted ? ", converted" : "", now.local ? ", on the card" : "",
             now.index + 1, now.count,
             now.error);
}
