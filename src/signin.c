#include "signin.h"
#include "clock.h"

#include <stdio.h>
#include <string.h>

#include "arcanist.h"
#include "camera.h"
#include "links.h"
#include "discover.h"
#include "job.h"
#include "library.h"
#include "offline.h"
#include "strings.h"
#include "ui.h"

#define CLIENT_NAME "Arcanist Player for PS4"
#define DEVICE_NAME "PlayStation 4"

typedef enum { S_RESUME, S_SERVER, S_SCAN, S_DEVICE, S_PASSWORD, S_CODE, S_SETUP, S_RECOVERY, S_HOME } screen_t;

// ── The work done off the drawing loop: its inputs are copied in before it starts, its results read once it's done.

typedef enum { W_NONE, W_RESUME, W_CONNECT, W_INVITE, W_DEVICE_START, W_POLL, W_LOGIN, W_CODE, W_CONFIRM, W_LOGOUT } work_kind_t;

static struct {
    work_kind_t kind;
    int gen;
    char base[256], user[96], password[128], code[64], invitation[72];
    arc_invitation_t invited;
    arc_server_t server;
    arc_device_t device;
    arc_session_t session;
    arc_second_factor_t factor;
    arc_totp_t totp;
    char codes[ARC_RECOVERY_CODES][32];
    int ncodes;
    arc_result_t result, result2;
    char err[160];
} w;

static void work(void *unused)
{
    (void)unused;
    w.err[0] = 0;
    w.result2 = ARC_ERROR;
    switch (w.kind) {
    case W_RESUME:
        w.result = arc_server_info(w.base, &w.server, w.err, sizeof w.err);
        if (w.result == ARC_OK)
            w.result2 = arc_refresh(&w.server, &w.session, w.err, sizeof w.err);
        break;
    case W_CONNECT:
        w.result = arc_server_info(w.base, &w.server, w.err, sizeof w.err);
        if (w.result == ARC_OK && w.server.device_login)
            w.result2 = arc_device_start(&w.server, CLIENT_NAME, DEVICE_NAME, &w.device, w.err, sizeof w.err);
        break;
    case W_INVITE:
        // An invitation: where it leads (its server's public address), then as a connection.
        w.result = arc_invitation_check(w.base, w.invitation, &w.invited, w.err, sizeof w.err);
        if (w.result == ARC_OK) {
            snprintf(w.base, sizeof w.base, "%s", w.invited.server_url);
            w.result = arc_server_info(w.base, &w.server, w.err, sizeof w.err);
            if (w.result == ARC_OK && w.server.device_login)
                w.result2 = arc_device_start(&w.server, CLIENT_NAME, DEVICE_NAME, &w.device, w.err, sizeof w.err);
        }
        break;
    case W_DEVICE_START:
        w.result = arc_device_start(&w.server, CLIENT_NAME, DEVICE_NAME, &w.device, w.err, sizeof w.err);
        break;
    case W_POLL:
        w.result = arc_device_poll(&w.server, &w.device, &w.session, w.err, sizeof w.err);
        break;
    case W_LOGIN:
        w.result = arc_login(&w.server, w.user, w.password, DEVICE_NAME, &w.session, &w.factor, w.err, sizeof w.err);
        if (w.result == ARC_SETUP_REQUIRED)
            w.result2 = arc_totp_setup(&w.server, w.factor.challenge, &w.totp, w.err, sizeof w.err);
        break;
    case W_CODE:
        w.result = arc_second_factor(&w.server, w.factor.challenge, w.code, &w.session, w.err, sizeof w.err);
        break;
    case W_CONFIRM:
        w.result = arc_totp_confirm(&w.server, w.factor.challenge, w.code, &w.session, w.codes, &w.ncodes, w.err, sizeof w.err);
        break;
    case W_LOGOUT:
        arc_logout(&w.server, &w.session);
        w.result = ARC_OK;
        break;
    default:
        break;
    }
}

// ── The screens' state (the drawing loop's own).

static screen_t screen = S_SERVER;
static int entered_home;
// Resuming found no server: how many times, and when it tries again by itself (0: it waits for the user).
static int resume_failed, resume_tries;
// Signed in without the server: the library opens offline.
static int home_offline;
static uint64_t resume_retry_at;
// Signing out waits for the library's last job.
static int logout_wanted;
static work_kind_t pending = W_NONE;
static int gen;

static char typed[256];
static arc_server_t server;
static arc_device_t device;
static uint64_t device_until, next_poll;
static int poll_interval;
static enum { D_WAITING, D_EXPIRED, D_DENIED } device_state;
static arc_session_t session;
static arc_second_factor_t factor;
static arc_totp_t totp;
static char codes[ARC_RECOVERY_CODES][32];
static int ncodes;
static char user[96], password[128], code[64];

// What the screen says under its content: an error, or news.
static char message[320];
static int message_error;

static char *ime_target;
static int ime_target_size;

static uint64_t now_us(void)
{
    return clock_us();
}

static void say(text_t t, int error)
{
    snprintf(message, sizeof message, "%s", T(t));
    message_error = error;
}

static void say_error_code(const char *code_text)
{
    snprintf(message, sizeof message, T(T_ERROR), code_text && code_text[0] ? code_text : "?");
    message_error = 1;
}

static void clear_message(void)
{
    message[0] = 0;
}

// Another screen, its first item focused. The server screen looks for Arcanist servers on the network each time.
static void go(screen_t s)
{
    if (s == S_HOME && screen != S_HOME) {
        // Signed in: the library and the player use this session from now on.
        arc_auth_set(&server, &session);
        entered_home = 1;
    }
    screen = s;
    ui_new_screen(0);
#ifndef SIGNIN_TOUR
    if (s == S_SERVER)
        discover_start();
#endif
}

static int start(work_kind_t kind)
{
    if (pending != W_NONE || job_busy())
        return 0;
    w.kind = kind;
    w.gen = gen;
    // W_CONNECT and W_INVITE take w.base (and w.invitation) as set by their caller.
    w.server = server;
    w.device = device;
    w.session = session;
    w.factor = factor;
    snprintf(w.user, sizeof w.user, "%s", user);
    snprintf(w.password, sizeof w.password, "%s", password);
    snprintf(w.code, sizeof w.code, "%s", code);
    if (!job_start(work, NULL))
        return 0;
    pending = kind;
    return 1;
}

static void begin_device(void)
{
    device = w.device;
    device_until = now_us() + (uint64_t)device.expires_in * 1000000ull;
    poll_interval = device.interval;
    next_poll = now_us() + (uint64_t)poll_interval * 1000000ull;
    device_state = D_WAITING;
}

static void signed_in(void)
{
    home_offline = 0;
    resume_failed = 0;
    resume_tries = 0;
    session = w.session;
    arc_session_save(server.base, &session);
    password[0] = 0;
    code[0] = 0;
    clear_message();
    go(S_HOME);
}

static void edit(char *target, int size, text_t title, ime_type_t type)
{
    if (ime_open(T(title), target, type, size - 1)) {
        ime_target = target;
        ime_target_size = size;
    }
}

static void connect_typed(void)
{
    if (!typed[0]) {
        edit(typed, sizeof typed, T_SERVER_FIELD, IME_URL);
        return;
    }
    arc_normalize(typed, w.base, sizeof w.base);
    // The search for servers stops first: in Cemu, a request while its UDP socket is in use comes out garbled (the
    // server answers 400). A few hundred milliseconds at most.
    discover_stop();
    gen++;
    clear_message();
    start(W_CONNECT);
}

static void sign_in_with_password(void)
{
    if (!user[0] || !password[0]) {
        say(T_FILL_BOTH, 1);
        return;
    }
    clear_message();
    start(W_LOGIN);
}

static void new_code(void)
{
    gen++;
    clear_message();
    start(W_DEVICE_START);
}

// ── What finished work means.

static void finished(void)
{
    work_kind_t kind = pending;
    pending = W_NONE;
    arc_result_t r = w.result;
    switch (kind) {
    case W_RESUME:
        if (r == ARC_OK)
            server = w.server;
        if ((r == ARC_OK || r == ARC_UNREACHABLE) && w.result2 != ARC_OK && w.result2 != ARC_SESSION_ENDED &&
            offline_count(NULL) > 0) {
            // No answer, and music on the card: the library offline (it keeps trying the server).
            home_offline = 1;
            resume_failed = 0;
            clear_message();
            go(S_HOME);
        } else if (r != ARC_OK || w.result2 == ARC_UNREACHABLE) {
            // No answer: the session stays. Tried again by itself a few times, then the screen offers to retry or to
            // change server.
            say(r == ARC_OK || r == ARC_UNREACHABLE ? T_UNREACHABLE : T_NOT_ARCANIST, 1);
            resume_failed = 1;
            if (resume_tries < 3)
                resume_retry_at = now_us() + 3000000ull;
        } else if (w.result2 == ARC_OK) {
            signed_in();
        } else {
            arc_session_forget();
            memset(&session, 0, sizeof session);
            say(T_SESSION_ENDED, 0);
            if (server.device_login)
                start(W_DEVICE_START);
            go(server.device_login ? S_DEVICE : S_PASSWORD);
        }
        break;
    case W_CONNECT:
    case W_INVITE:
        if (r == ARC_INVITATION_INVALID) {
            say(T_INVITATION_INVALID, 1);
            break;
        }
        if (r != ARC_OK) {
            say(r == ARC_UNREACHABLE ? T_UNREACHABLE : T_NOT_ARCANIST, 1);
            break;
        }
        snprintf(typed, sizeof typed, "%s", w.server.base);
        server = w.server;
        // Remember the address even before signing in.
        {
            arc_session_t none;
            memset(&none, 0, sizeof none);
            arc_session_save(server.base, &none);
        }
        if (server.device_login && w.result2 == ARC_OK) {
            begin_device();
            go(S_DEVICE);
        } else {
            go(S_PASSWORD);
            if (server.device_login)
                say_error_code(w.err);
        }
        // Who sent the invitation, on the sign-in screen.
        if (kind == W_INVITE && w.invited.invited_by[0]) {
            snprintf(message, sizeof message, T(T_INVITED_BY), w.invited.invited_by);
            message_error = 0;
        }
        break;
    case W_DEVICE_START:
        if (w.gen != gen)
            break;
        if (r == ARC_OK) {
            begin_device();
        } else {
            device_state = D_EXPIRED;
            if (r == ARC_UNREACHABLE)
                say(T_UNREACHABLE, 1);
            else
                say_error_code(w.err);
        }
        break;
    case W_POLL:
        if (w.gen != gen)
            break;
        if (r == ARC_OK) {
            signed_in();
        } else if (r == ARC_SLOW_DOWN) {
            poll_interval += 5;
        } else if (r == ARC_DENIED) {
            device_state = D_DENIED;
        } else if (r == ARC_EXPIRED) {
            device_state = D_EXPIRED;
        }
        // Pending, or no answer this time: ask again later.
        next_poll = now_us() + (uint64_t)poll_interval * 1000000ull;
        break;
    case W_LOGIN:
        if (r == ARC_OK) {
            signed_in();
        } else if (r == ARC_SECOND_FACTOR) {
            factor = w.factor;
            code[0] = 0;
            clear_message();
            if (!(factor.methods & (ARC_METHOD_TOTP | ARC_METHOD_RECOVERY)))
                say(T_PASSKEY_ONLY, 1);
            go(S_CODE);
        } else if (r == ARC_SETUP_REQUIRED) {
            factor = w.factor;
            if (w.result2 == ARC_OK) {
                totp = w.totp;
                code[0] = 0;
                clear_message();
                go(S_SETUP);
            } else {
                say_error_code(w.err);
            }
        } else if (r == ARC_INVALID_CREDENTIALS) {
            say(T_INVALID_CREDENTIALS, 1);
            password[0] = 0;
            ui_set_focus(1);
        } else if (r == ARC_DISABLED) {
            say(T_ACCOUNT_DISABLED, 1);
        } else if (r == ARC_THROTTLED) {
            say(T_THROTTLED, 1);
        } else if (r == ARC_UNREACHABLE) {
            say(T_UNREACHABLE, 1);
        } else {
            say_error_code(w.err);
        }
        break;
    case W_CODE:
    case W_CONFIRM:
        if (r == ARC_OK) {
            if (kind == W_CONFIRM && w.ncodes > 0) {
                session = w.session;
                arc_session_save(server.base, &session);
                memcpy(codes, w.codes, sizeof codes);
                ncodes = w.ncodes;
                password[0] = code[0] = 0;
                clear_message();
                go(S_RECOVERY);
            } else {
                signed_in();
            }
        } else if (r == ARC_INVALID_CODE) {
            say(T_INVALID_CODE, 1);
            code[0] = 0;
            ui_set_focus(0);
        } else if (r == ARC_CHALLENGE_EXPIRED) {
            password[0] = 0;
            go(S_PASSWORD);
            ui_set_focus(1);
            say(T_CHALLENGE_EXPIRED, 1);
        } else if (r == ARC_THROTTLED) {
            say(T_THROTTLED, 1);
        } else if (r == ARC_UNREACHABLE) {
            say(T_UNREACHABLE, 1);
        } else {
            say_error_code(w.err);
        }
        break;
    case W_LOGOUT:
        arc_session_forget();
        memset(&session, 0, sizeof session);
        clear_message();
        if (server.device_login) {
            new_code();
            device_state = D_WAITING;
            device.user_code[0] = 0;
            go(S_DEVICE);
        } else {
            go(S_PASSWORD);
        }
        break;
    default:
        break;
    }
}

// ── Drawing.

static void header(void)
{
    ui_rect(48, 34, 6, 26, C_ACCENT);
    ui_text(66, 56, C_TEXT, 1.1f, T(T_APP_TITLE));
    if (server.base[0]) {
        char where[400];
        if (server.name[0])
            snprintf(where, sizeof where, "%s  ·  %s", server.name, server.base);
        else
            snprintf(where, sizeof where, "%s", server.base);
        int tw = ui_text_width(0.8f, where);
        ui_text(UI_W - 48 - tw, 54, C_MUTED, 0.8f, where);
    }
}

static void status_line(int x, int y, int width)
{
    if (pending != W_NONE && pending != W_POLL) {
        ui_spinner(x + 12, y - 8, 10);
        ui_text(x + 34, y, C_MUTED, 0.95f, T(pending == W_RESUME ? T_RESUMING : (pending == W_CONNECT || pending == W_INVITE) ? T_CONNECTING : T_SIGNING_IN));
    } else if (message[0]) {
        ui_text_wrapped(x, y, width, message_error ? C_ERROR : C_OK, 0.95f, message);
    }
}

static void start_resume(void)
{
    snprintf(w.base, sizeof w.base, "%s", server.base);
    w.session = session;
    w.kind = W_RESUME;
    w.gen = gen;
    resume_tries++;
    resume_retry_at = 0;
    if (job_start(work, NULL))
        pending = W_RESUME;
}

static void screen_resume(void)
{
    if (resume_failed && !logout_wanted) {
        // The session is kept: try again (by itself a few times), or go to another server.
        if (resume_retry_at && pending == W_NONE && now_us() >= resume_retry_at)
            start_resume();
        ui_text(80, 150, C_TEXT, 1.4f, T(T_RESUMING));
        ui_text_wrapped(80, 196, 800, C_ERROR, 0.95f, message);
        if (ui_button(80, 280, 260, 56, T(T_RETRY)) && pending == W_NONE) {
            resume_tries = 0;
            start_resume();
        }
        if (ui_button(360, 280, 260, 56, T(T_CHANGE_SERVER))) {
            resume_failed = 0;
            clear_message();
            go(S_SERVER);
        }
        if (resume_retry_at || pending == W_RESUME)
            ui_spinner(UI_W - 80, 150, 12);
        return;
    }
    ui_spinner(UI_W / 2, UI_H / 2 - 20, 22);
    ui_text_centered(UI_W / 2, UI_H / 2 + 40, C_MUTED, 1.0f, T(pending == W_LOGOUT || logout_wanted ? T_SIGN_OUT : T_RESUMING));
}

int signin_offline(void)
{
    return home_offline;
}

int signin_entered_home(void)
{
    int e = entered_home;
    entered_home = 0;
    return e;
}

void signin_sign_out(void)
{
    // The session as it is now (its tokens may have been refreshed since signing in).
    arc_auth_get(NULL, &session);
    library_close();
    arc_auth_clear();
    logout_wanted = 1;
    clear_message();
    screen = S_RESUME;
    ui_new_screen(0);
}

void signin_session_ended(void)
{
    library_close();
    arc_auth_clear();
    arc_session_forget();
    memset(&session, 0, sizeof session);
    say(T_SESSION_ENDED, 0);
    if (server.device_login) {
        device.user_code[0] = 0;
        device_state = D_WAITING;
        gen++;
        start(W_DEVICE_START);
        go(S_DEVICE);
    } else {
        go(S_PASSWORD);
    }
}

int signin_is_home(void)
{
    return screen == S_HOME;
}

void signin_describe(char *out, int size)
{
    static const char *names[] = { "resume", "server", "scan", "device", "password", "code", "setup", "recovery", "home" };
    snprintf(out, (size_t)size, "signin screen=%s server=%s code=%s message=\"%s\"", names[screen], server.base, device.user_code, message);
}

static void open_scanner(camera_side_t side);

// The server screen's items: the address field and Continue first (0 and 1, whatever was found), then each server found.
#define ITEM_FIELD 0
#define ITEM_CONTINUE 1

#define ITEM_FIRST_FOUND 2

static void screen_server(void)
{
    static int was_searching;
    ui_text(80, 120, C_TEXT, 1.6f, T(T_SERVER_TITLE));

    discovered_t found[DISCOVER_MAX];
    int searched = 0;
    int n = discover_results(found, DISCOVER_MAX, &searched);
    int searching = discover_running();
    const int rows = 3;
    int shown = n < rows ? n : rows;
    // A search just ended with servers, and nothing was typed: the first one is the likely choice.
    if (was_searching && !searching && shown && !typed[0] && ui_focus() == ITEM_FIELD)
        ui_set_focus(ITEM_FIRST_FOUND);
    was_searching = searching;

    // Where things go: the servers found under the title, then the field.
    int list_y = 184;
    int after = list_y + shown * 66 + ((searching || (searched && !n)) ? 50 : 0);
    int fy = after + 30 > 330 ? after + 30 : 330;

    // Or by hand, or from a QR code (registered first: items 0, 1 and 2).
    // (No QR scanning on the PS4: the address is typed or found.)
    if (ui_field(80, fy, 560, T(T_OR_TYPE), typed, T(T_SERVER_PLACEHOLDER), 0))
        edit(typed, sizeof typed, T_SERVER_FIELD, IME_URL);
    if (ui_button(656, fy + 10, 224, 46, T(T_CONTINUE)))
        connect_typed();
    status_line(80, fy + 100 < 480 ? fy + 100 : 480, 800);

    // The Arcanist servers DLNA found, one row each; choosing one connects to it.
    ui_text(80, 168, C_MUTED, 0.9f, T(T_FOUND_TITLE));
    int y = list_y;
    for (int i = 0; i < shown; i++) {
        char sub[340];
        snprintf(sub, sizeof sub, "%s%s%s", found[i].base, found[i].version[0] ? "  ·  " : "", found[i].version);
        if (ui_list_item(80, y, 800, 58, found[i].name, sub)) {
            snprintf(typed, sizeof typed, "%s", found[i].base);
            connect_typed();
        }
        y += 66;
    }
    if (searching) {
        ui_spinner(92, y + 22, 9);
        ui_text(112, y + 30, C_MUTED, 0.9f, T(T_SEARCHING));
    } else if (searched && n == 0) {
        ui_text_wrapped(80, y + 30, 800, C_MUTED, 0.9f, T(T_NONE_FOUND));
    }

    glyph_t g[] = { G_TRIANGLE };
    const char *l[] = { T(T_SEARCH_AGAIN) };
    int h = ui_hints(g, l, 1);
    if ((h == 0 || ui_pressed(BTN_X)) && !searching)
        discover_start();
}

// ── Scanning a QR code with the camera.

static char last_scanned[256];
static int camera_failed;

static void open_scanner(camera_side_t side)
{
    clear_message();
    last_scanned[0] = 0;
    camera_failed = !camera_open(side);
    go(S_SCAN);
}

static void close_scanner(void)
{
    camera_close();
}

static void screen_scan(void)
{
    camera_update();
    // The preview, with corners marking where the code goes.
    int px = 60, py = 96, pw = 480, ph = 360;
    ui_rect(px - 4, py - 4, pw + 8, ph + 8, RGBA8(40, 40, 70, 255));
    if (!camera_failed && camera_texture()) {
        // The front camera is shown as a mirror, as people expect.
        if (camera_side() == CAMERA_FRONT)
            gfx_draw_part(camera_texture(), (float)px, (float)py, (float)pw, (float)ph, 1, 0, 0, 1, RGBA8(255, 255, 255, 255));
        else
            gfx_draw(camera_texture(), (float)px, (float)py, (float)pw, (float)ph, RGBA8(255, 255, 255, 255));
        int cx = px + pw / 2, cy = py + ph / 2, half = 130, arm = 34, t = 4;
        uint32_t c = RGBA8(255, 255, 255, 220);
        ui_rect(cx - half, cy - half, arm, t, c);
        ui_rect(cx - half, cy - half, t, arm, c);
        ui_rect(cx + half - arm, cy - half, arm, t, c);
        ui_rect(cx + half - t, cy - half, t, arm, c);
        ui_rect(cx - half, cy + half - t, arm, t, c);
        ui_rect(cx - half, cy + half - arm, t, arm, c);
        ui_rect(cx + half - arm, cy + half - t, arm, t, c);
        ui_rect(cx + half - t, cy + half - arm, t, arm, c);
    } else {
        ui_text_wrapped(px + 24, py + ph / 2 - 20, pw - 48, C_MUTED, 0.95f, T(T_NO_CAMERA));
    }

    int x = 570;
    ui_text(x, 130, C_TEXT, 1.35f, T(T_SCAN_TITLE));
    int y = ui_text_wrapped(x, 172, 340, C_MUTED, 0.9f, T(T_SCAN_HINT));
    if (message[0])
        ui_text_wrapped(x, y + 16, 340, message_error ? C_ERROR : C_OK, 0.9f, message);

    // What the decoder found: an Arcanist's address or invitation goes on as if typed.
    const char *text = camera_failed ? NULL : qrscan_poll();
    if (text && strncmp(text, last_scanned, sizeof last_scanned - 1)) {
        snprintf(last_scanned, sizeof last_scanned, "%s", text);
        link_t link;
        switch (link_parse(text, &link)) {
        case LINK_CONNECT:
        case LINK_ADDRESS:
            close_scanner();
            snprintf(typed, sizeof typed, "%s", link.url);
            go(S_SERVER);
            connect_typed();
            return;
        case LINK_INVITATION:
            close_scanner();
            snprintf(typed, sizeof typed, "%s", link.url);
            go(S_SERVER);
            snprintf(w.base, sizeof w.base, "%s", link.url);
            snprintf(w.invitation, sizeof w.invitation, "%s", link.code);
            gen++;
            clear_message();
            start(W_INVITE);
            return;
        case LINK_P2P:
            say(T_SCAN_P2P, 1);
            break;
        default:
            say(T_SCAN_NOT_ARCANIST, 1);
            break;
        }
    }

    glyph_t g[] = { ui_back_glyph(), G_SQUARE };
    const char *l[] = { T(T_BACK), T(T_SWITCH_CAMERA) };
    int h = ui_hints(g, l, camera_failed ? 1 : 2);
    if (ui_back() || h == 0) {
        close_scanner();
        clear_message();
        go(S_SERVER);
    } else if (!camera_failed && (ui_pressed(BTN_Y) || h == 1)) {
        open_scanner(camera_side() == CAMERA_BACK ? CAMERA_FRONT : CAMERA_BACK);
    }
}

static void screen_device(void)
{
    uint64_t now = now_us();
    int remaining = device_until > now ? (int)((device_until - now) / 1000000ull) : 0;
    if (device_state == D_WAITING && device.user_code[0] && remaining == 0)
        device_state = D_EXPIRED;
    if (device_state == D_WAITING && device.user_code[0] && pending == W_NONE && now >= next_poll)
        start(W_POLL);

    // The QR code on a white card, the code and where to type it beside it.
    ui_rect(72, 112, 316, 316, RGBA8(255, 255, 255, 255));
    if (device.url_complete[0] && device_state == D_WAITING)
        ui_qr(device.url_complete, 80, 120, 300);
    else
        ui_spinner(230, 270, 22);

    int x = 430;
    ui_text(x, 146, C_TEXT, 1.4f, T(T_DEVICE_TITLE));
    ui_text_wrapped(x, 190, 470, C_MUTED, 0.95f, T(T_DEVICE_SCAN));
    int y = ui_text_wrapped(x, 236, 470, C_MUTED, 0.95f, T(T_DEVICE_OR_OPEN));
    y = ui_text_wrapped(x, y, 470, C_ACCENT_2, 0.95f, device.url[0] ? device.url : "…");
    ui_text(x, y + 6, C_MUTED, 0.95f, T(T_DEVICE_AND_TYPE));
    ui_text(x, y + 74, device_state == D_WAITING ? C_TEXT : C_MUTED, 2.6f, device.user_code[0] ? device.user_code : "····-····");

    int sy = y + 128;
    if (device_state == D_WAITING && device.user_code[0]) {
        ui_spinner(x + 12, sy - 8, 10);
        ui_text(x + 34, sy, C_MUTED, 0.95f, T(T_DEVICE_WAITING));
        char left[96];
        snprintf(left, sizeof left, T(T_DEVICE_EXPIRES), remaining / 60, remaining % 60);
        ui_text(x, sy + 30, RGBA8(120, 122, 160, 255), 0.85f, left);
    } else if (device_state != D_WAITING) {
        ui_text(x, sy, C_ERROR, 0.95f, T(device_state == D_DENIED ? T_DEVICE_DENIED : T_DEVICE_EXPIRED));
        if (ui_button(x, sy + 18, 240, 48, T(T_DEVICE_NEW_CODE)))
            new_code();
    }
    if (message[0] && device_state == D_WAITING)
        ui_text_wrapped(80, 466, 820, message_error ? C_ERROR : C_MUTED, 0.85f, message);

    glyph_t g[] = { G_TRIANGLE, ui_back_glyph() };
    const char *l[] = { T(T_USE_PASSWORD), T(T_CHANGE_SERVER) };
    int h = ui_hints(g, l, 2);
    if (ui_pressed(BTN_X) || h == 0) {
        clear_message();
        go(S_PASSWORD);
    } else if (ui_back() || h == 1) {
        gen++;
        clear_message();
        go(S_SERVER);
    }
}

static void screen_password(void)
{
    ui_text(80, 140, C_TEXT, 1.6f, T(T_PASSWORD_TITLE));
    if (ui_field(80, 200, 520, T(T_USER), user, NULL, 0))
        edit(user, sizeof user, T_USER, IME_TEXT);
    if (ui_field(80, 290, 520, T(T_PASSWORD), password, NULL, 1))
        edit(password, sizeof password, T_PASSWORD, IME_PASSWORD);
    if (ui_button(80, 382, 280, 54, T(T_SIGN_IN)))
        sign_in_with_password();
    status_line(80, 476, 800);

    glyph_t g[] = { G_TRIANGLE, ui_back_glyph() };
    const char *l[] = { T(T_USE_QR), T(T_BACK) };
    int h = server.device_login ? ui_hints(g, l, 2) : (ui_hints(g + 1, l + 1, 1) == 0 ? 1 : -1);
    if (server.device_login && (ui_pressed(BTN_X) || h == 0)) {
        clear_message();
        if (device_state != D_WAITING || !device.user_code[0])
            new_code();
        go(S_DEVICE);
    } else if (ui_back() || h == 1) {
        clear_message();
        go(server.device_login ? S_DEVICE : S_SERVER);
    }
}

static void screen_code(void)
{
    ui_text(80, 140, C_TEXT, 1.6f, T(T_CODE_TITLE));
    int can_type = factor.methods & (ARC_METHOD_TOTP | ARC_METHOD_RECOVERY);
    if (can_type) {
        text_t hint = (factor.methods & ARC_METHOD_TOTP) && (factor.methods & ARC_METHOD_RECOVERY) ? T_CODE_HINT_BOTH
                      : (factor.methods & ARC_METHOD_TOTP)                                     ? T_CODE_HINT_APP
                                                                                                : T_CODE_HINT_RECOVERY;
        ui_text_wrapped(80, 186, 760, C_MUTED, 0.95f, T(hint));
        // Recovery codes have letters: the number pad only when the app's code is the only way.
        ime_type_t type = (factor.methods & ARC_METHOD_RECOVERY) ? IME_TEXT : IME_NUMBER;
        if (ui_field(80, 250, 360, T(T_CODE_FIELD), code, "123 456", 0))
            edit(code, sizeof code, T_CODE_FIELD, type);
        if (ui_button(80, 342, 280, 54, T(T_VERIFY))) {
            if (code[0])
                start(W_CODE);
            else
                edit(code, sizeof code, T_CODE_FIELD, type);
        }
        status_line(80, 440, 800);
    } else {
        ui_text_wrapped(80, 200, 760, C_ERROR, 1.0f, T(T_PASSKEY_ONLY));
    }
    glyph_t g[] = { G_TRIANGLE, ui_back_glyph() };
    const char *l[] = { T(T_USE_QR), T(T_BACK) };
    int h = server.device_login ? ui_hints(g, l, 2) : (ui_hints(g + 1, l + 1, 1) == 0 ? 1 : -1);
    if (server.device_login && (ui_pressed(BTN_X) || h == 0)) {
        clear_message();
        new_code();
        go(S_DEVICE);
    } else if (ui_back() || h == 1) {
        clear_message();
        go(S_PASSWORD);
    }
}

static void screen_setup(void)
{
    ui_rect(72, 112, 276, 276, RGBA8(255, 255, 255, 255));
    ui_qr(totp.uri, 80, 120, 260);
    int x = 390;
    ui_text(x, 140, C_TEXT, 1.3f, T(T_SETUP_TITLE));
    int y = ui_text_wrapped(x, 178, 500, C_MUTED, 0.9f, T(T_SETUP_HINT));
    ui_text(x, y + 4, C_MUTED, 0.9f, T(T_SETUP_SECRET));
    // The key in groups of four, easier to type.
    char grouped[200];
    int n = 0;
    for (int i = 0; totp.secret[i] && n < (int)sizeof grouped - 2; i++) {
        if (i && i % 4 == 0)
            grouped[n++] = ' ';
        grouped[n++] = totp.secret[i];
    }
    grouped[n] = 0;
    y = ui_text_wrapped(x, y + 34, 500, C_ACCENT_2, 0.95f, grouped);
    ui_text(x, y + 4, C_MUTED, 0.9f, T(T_SETUP_CODE_HINT));
    if (ui_field(x, y + 40, 240, T(T_CODE_FIELD), code, "123 456", 0))
        edit(code, sizeof code, T_CODE_FIELD, IME_NUMBER);
    if (ui_button(x + 260, y + 50, 220, 46, T(T_VERIFY))) {
        if (code[0])
            start(W_CONFIRM);
        else
            edit(code, sizeof code, T_CODE_FIELD, IME_NUMBER);
    }
    status_line(80, 470, 820);
    glyph_t g[] = { ui_back_glyph() };
    const char *l[] = { T(T_BACK) };
    if (ui_hints(g, l, 1) == 0 || ui_back()) {
        clear_message();
        go(S_PASSWORD);
    }
}

static void screen_recovery(void)
{
    ui_text(80, 140, C_TEXT, 1.6f, T(T_RECOVERY_TITLE));
    ui_text_wrapped(80, 184, 800, C_MUTED, 0.95f, T(T_RECOVERY_HINT));
    for (int i = 0; i < ncodes; i++) {
        int col = i % 2, row = i / 2;
        ui_text(110 + col * 330, 260 + row * 34, C_ACCENT_2, 1.15f, codes[i]);
    }
    // No way back: they are shown only now.
    if (ui_button(80, 450, 300, 52, T(T_SAVED_THEM))) {
        ncodes = 0;
        memset(codes, 0, sizeof codes);
        go(S_HOME);
    }
}

static signin_out_t screen_home(void)
{
    char who[200];
    snprintf(who, sizeof who, T(T_SIGNED_IN_AS), session.display_name[0] ? session.display_name : session.user_name);
    ui_text(80, 160, C_TEXT, 1.5f, who);
    char where[160];
    snprintf(where, sizeof where, T(T_ON_SERVER), server.name[0] ? server.name : server.base);
    ui_text(80, 200, C_MUTED, 1.0f, where);
    signin_out_t out = SIGNIN_STAY;
    if (ui_button(80, 270, 320, 56, T(T_OPEN_PROVIZ)))
        out = SIGNIN_OPEN_SHOW;
    if (ui_button(80, 344, 320, 56, T(T_SIGN_OUT)))
        start(W_LOGOUT);
    status_line(80, 452, 800);
    return out;
}

#ifdef SIGNIN_TOUR
#ifndef SIGNIN_TOUR_SERVER
#define SIGNIN_TOUR_SERVER "http://192.168.1.20:8484"
#endif

// What the scanner "reads" in the tour: Arcanist's Connect by address code for SIGNIN_TOUR_SERVER (.env's
// ARCANIST_SERVER, through build.ps1 -Tour).
static void tour_inject_connect(void)
{
    char escaped[256], link[320];
    arc_escape(SIGNIN_TOUR_SERVER, escaped, sizeof escaped);
    snprintf(link, sizeof link, "arcanist://connect?url=%s&name=Arcanist", escaped);
    qrscan_inject(link);
}

// The tour (cmake -DTOUR=ON): each screen with made-up data, no network, for looking at them (run-vita3k.ps1 -Tour).
int signin_tour(int step)
{
    if (step == 17 || step == 18) {
        if (step == 17)
            tour_inject_connect();
        return 1;
    }
    snprintf(server.base, sizeof server.base, "http://192.168.1.20:8484");
    snprintf(server.name, sizeof server.name, "Arcanist");
    server.device_login = 1;
    snprintf(device.user_code, sizeof device.user_code, "WXYZ-2345");
    snprintf(device.url, sizeof device.url, "https://music.example.com/admin/device");
    snprintf(device.url_complete, sizeof device.url_complete, "https://music.example.com/admin/device?code=WXYZ-2345");
    device_until = now_us() + 540000000ull;
    next_poll = (uint64_t)-1;
    device_state = D_WAITING;
    clear_message();
    switch (step) {
    case 0:
        discover_fake(NULL, 0);
        snprintf(typed, sizeof typed, "192.168.1.20");
        go(S_SERVER);
        break;
    case 1:
        discover_fake(NULL, 0);
        snprintf(typed, sizeof typed, "192.168.1.30");
        go(S_SERVER);
        say(T_UNREACHABLE, 1);
        ui_set_focus(ITEM_CONTINUE);
        break;
    case 2:
        go(S_DEVICE);
        break;
    case 3:
        go(S_DEVICE);
        device_state = D_EXPIRED;
        break;
    case 4:
        snprintf(user, sizeof user, "ana");
        snprintf(password, sizeof password, "hunter22");
        go(S_PASSWORD);
        ui_set_focus(2);
        say(T_INVALID_CREDENTIALS, 1);
        break;
    case 5:
        factor.methods = ARC_METHOD_TOTP | ARC_METHOD_RECOVERY;
        code[0] = 0;
        go(S_CODE);
        break;
    case 6:
        factor.methods = ARC_METHOD_PASSKEY;
        go(S_CODE);
        break;
    case 7:
        snprintf(totp.secret, sizeof totp.secret, "JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP");
        snprintf(totp.uri, sizeof totp.uri, "otpauth://totp/Arcanist:ana?secret=JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Arcanist");
        go(S_SETUP);
        break;
    case 8:
        ncodes = 10;
        for (int i = 0; i < ncodes; i++)
            snprintf(codes[i], sizeof codes[i], "%04x-%04x-%04x", 0x1a2b + i * 97, 0x3c4d + i * 31, 0x5e6f + i * 13);
        go(S_RECOVERY);
        break;
    case 9:
        snprintf(session.user_name, sizeof session.user_name, "ana");
        snprintf(session.display_name, sizeof session.display_name, "Ana");
        go(S_HOME);
        break;
    // Navigation (signin_tour_input says what is pressed or touched).
    case 10: // password: down from User to Password
    case 11: // password: down twice, to Sign in
    case 12: // password: a finger on Sign in
        snprintf(user, sizeof user, "ana");
        password[0] = 0;
        go(S_PASSWORD);
        break;
    case 13: // setup: right from the code to Verify, side by side
        snprintf(totp.secret, sizeof totp.secret, "JBSWY3DPEHPK3PXP");
        snprintf(totp.uri, sizeof totp.uri, "otpauth://totp/Arcanist:ana?secret=JBSWY3DPEHPK3PXP&issuer=Arcanist");
        go(S_SETUP);
        break;
    case 14: // home: down, to Sign out
        snprintf(session.display_name, sizeof session.display_name, "Ana");
        go(S_HOME);
        break;
    case 15: // code screen: a finger on the Back hint (lifted, it goes back: no network)
        factor.methods = ARC_METHOD_TOTP;
        go(S_CODE);
        break;
    case 16: // the scanner, with the real camera (in Vita3K, the image it is set to show)
        server.base[0] = server.name[0] = 0;
        typed[0] = 0;
        discover_fake(NULL, 0);
        open_scanner(CAMERA_BACK);
        break;
    case 17: // the scanner reads Arcanist's Connect by address code of the LAN server (made up: see qrscan_inject)
        tour_inject_connect();
        break;
    case 18: // where it led: connected, the device's code shown (nothing reset)
        break;
    case 19: { // the servers found on the network, the first one focused
        static const discovered_t fake[] = {
            { "Arcanist", "0.1.0-edge.45", "http://192.168.1.20:8484", "uuid:1" },
            { "Arcanist (NAS)", "0.1.0-alpha.7", "http://192.168.1.2:8484", "uuid:2" },
        };
        close_scanner();
        discover_fake(fake, 2);
        typed[0] = 0;
        clear_message();
        go(S_SERVER);
        ui_set_focus(ITEM_FIRST_FOUND);
        break;
    }
    default:
        return 0;
    }
    return 1;
}

// The tour's record of a step: where it ended up (ux0:data/arcanist/tour.log), for checking it without a screen.
void signin_tour_state(char *out, int size)
{
    static const char *const names[] = { "resume", "server", "scan", "device", "password", "code", "setup", "recovery", "home" };
    unsigned frames, decoded, seen, mean;
    int read;
    camera_stats(&frames, &decoded, &seen, &mean, &read);
    snprintf(out, size, "screen=%s typed=%s server=%s name=%s code=%s camera=%d (frames %u decoded %u codes %u grey %u read 0x%08X) busy=%d message=%s",
             names[screen], typed, server.base, server.name, device.user_code, camera_is_open(), frames, decoded, seen, mean, (unsigned)read,
             pending != W_NONE, message);
}

void signin_tour_input(int step, int press, unsigned *buttons, int *touch, int *x, int *y)
{
    *buttons = 0;
    *touch = 0;
    switch (step) {
    case 10:
    case 13:
        if (press == 0)
            *buttons = step == 10 ? BTN_DOWN : BTN_RIGHT;
        break;
    case 11:
    case 14:
        if (press == 0 || press == 2)
            *buttons = BTN_DOWN;
        break;
    case 12:
        *touch = 1, *x = 200, *y = 408;
        break;
    case 15:
        *touch = 1, *x = UI_W - 160, *y = UI_H - 26;
        break;
    }
}
#endif

void signin_init(void)
{
    char base[256];
    if (arc_session_load(base, sizeof base, &session)) {
        snprintf(typed, sizeof typed, "%s", base);
        snprintf(w.base, sizeof w.base, "%s", base);
        snprintf(server.base, sizeof server.base, "%s", base);
        snprintf(user, sizeof user, "%s", session.user_name);
        if (session.refresh[0]) {
            go(S_RESUME);
            start_resume();
            return;
        }
        // Known server, nobody signed in: straight to its sign-in.
        go(S_SERVER);
        ui_set_focus(1);
        start(W_CONNECT);
        return;
    }
    go(S_SERVER);
}

signin_out_t signin_frame(void)
{
#ifndef SIGNIN_TOUR
    if (screen == S_HOME)
        return SIGNIN_HOME;
    if (logout_wanted && pending == W_NONE && !job_busy() && start(W_LOGOUT))
        logout_wanted = 0;
#endif
    ui_begin_frame();
    if (pending != W_NONE && !job_busy())
        finished();
    if (ime_target) {
        char text[512];
        ime_state_t s = ime_poll(text, sizeof text);
        if (s == IME_DONE || s == IME_CANCELED) {
            if (s == IME_DONE) {
                snprintf(ime_target, ime_target_size, "%s", text);
                // On to what comes next.
                if (screen == S_SERVER || screen == S_CODE || screen == S_SETUP)
                    ui_set_focus(1);
                else if (screen == S_PASSWORD)
                    ui_set_focus(ime_target == user ? 1 : 2);
            }
            ime_target = NULL;
        }
    }

    ui_background();
    header();
    signin_out_t out = SIGNIN_STAY;
    // While work runs, the screen shows but takes no input that would start more (polling aside).
    switch (screen) {
    case S_RESUME:
        screen_resume();
        break;
    case S_SERVER:
        screen_server();
        break;
    case S_SCAN:
        screen_scan();
        break;
    case S_DEVICE:
        screen_device();
        break;
    case S_PASSWORD:
        screen_password();
        break;
    case S_CODE:
        screen_code();
        break;
    case S_SETUP:
        screen_setup();
        break;
    case S_RECOVERY:
        screen_recovery();
        break;
    case S_HOME:
        out = screen_home();
        break;
    }
    ui_end_frame();
    return out;
}

// ── The TV while signing in: the device's code in big (people sign in from a phone on the sofa), else what to do on
// the GamePad.
void signin_tv(int w, int h)
{
    ui_background_sized(w, h);
    if (screen == S_DEVICE && device.url_complete[0] && device_state == D_WAITING) {
        int q = 440, qx = 150, qy = (h - q) / 2;
        ui_rect(qx - 12, qy - 12, q + 24, q + 24, RGBA8(255, 255, 255, 255));
        ui_qr(device.url_complete, qx, qy, q);
        int x = qx + q + 90;
        ui_text(x, qy + 40, C_TEXT, 2.0f, T(T_DEVICE_TITLE));
        int y = ui_text_wrapped(x, qy + 110, 560, C_MUTED, 1.3f, T(T_DEVICE_SCAN));
        y = ui_text_wrapped(x, y + 20, 560, C_MUTED, 1.3f, T(T_DEVICE_OR_OPEN));
        y = ui_text_wrapped(x, y, 560, C_ACCENT_2, 1.3f, device.url);
        ui_text(x, y + 6, C_MUTED, 1.3f, T(T_DEVICE_AND_TYPE));
        ui_text(x, y + 110, C_TEXT, 3.6f, device.user_code);
        return;
    }
    ui_text_centered(w / 2, h / 2 - 20, C_TEXT, 2.6f, "Arcanist Player");
    ui_text_centered(w / 2, h / 2 + 40, C_MUTED, 1.3f, T(T_TV_USE_GAMEPAD));
}

// The autotest's "do server <address>": as if it were typed and Continue chosen.
void signin_command(const char *cmd, const char *arg)
{
    if (!strcmp(cmd, "server")) {
        snprintf(typed, sizeof typed, "%s", arg);
        connect_typed();
    }
}
