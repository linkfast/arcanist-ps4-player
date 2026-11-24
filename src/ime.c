// See ime.h. The dialog's text is UTF-16 (the header calls it wchar_t, which is 4 bytes for clang here: the buffers are
// uint16_t and cast).
#include "ime.h"

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>
#include <orbis/CommonDialog.h>
#include <orbis/ImeDialog.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <stdio.h>
#include <string.h>

#include "log.h"
#include "ui.h"

#define MAX_TEXT 512

static ime_state_t state = IME_IDLE;
static int ready;
static uint16_t text16[MAX_TEXT + 1], title16[128];
static char result[MAX_TEXT * 3 + 1];

static void to_utf16(const char *s, uint16_t *out, int size)
{
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (p && *p && n < size - 1) {
        uint32_t c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more)
            c &= 0x3F >> more;
        while (more-- && (*p & 0xC0) == 0x80)
            c = (c << 6) | (*p++ & 0x3F);
        if (c >= 0x10000) {
            if (n + 2 >= size)
                break;
            c -= 0x10000;
            out[n++] = (uint16_t)(0xD800 + (c >> 10));
            out[n++] = (uint16_t)(0xDC00 + (c & 0x3FF));
        } else {
            out[n++] = (uint16_t)c;
        }
    }
    out[n] = 0;
}

static void to_utf8(const uint16_t *s, char *out, int size)
{
    int n = 0;
    while (s && *s && n < size - 1) {
        uint32_t c = *s++;
        if (c >= 0xD800 && c < 0xDC00 && *s >= 0xDC00 && *s < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (*s++ - 0xDC00);
        int k = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (n + k >= size)
            break;
        if (k == 1) {
            out[n] = (char)c;
        } else if (k == 2) {
            out[n] = (char)(0xC0 | (c >> 6));
            out[n + 1] = (char)(0x80 | (c & 0x3F));
        } else if (k == 3) {
            out[n] = (char)(0xE0 | (c >> 12));
            out[n + 1] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[n + 2] = (char)(0x80 | (c & 0x3F));
        } else {
            out[n] = (char)(0xF0 | (c >> 18));
            out[n + 1] = (char)(0x80 | ((c >> 12) & 0x3F));
            out[n + 2] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[n + 3] = (char)(0x80 | (c & 0x3F));
        }
        n += k;
    }
    out[n] = 0;
}

static int prepare(void)
{
    if (ready)
        return 1;
    int rc = sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG);
    if (rc < 0)
        app_log("ime: load module 0x%08x", (unsigned)rc);
    rc = sceCommonDialogInitialize();
    if (rc < 0 && rc != (int)0x80B80002) // already initialized
        app_log("ime: common dialog 0x%08x", (unsigned)rc);
    ready = 1;
    return 1;
}

int ime_open(const char *title, const char *initial, ime_type_t type, int max_length)
{
    if (state == IME_RUNNING || !prepare())
        return 0;
    if (max_length <= 0 || max_length > MAX_TEXT)
        max_length = MAX_TEXT;
    to_utf16(initial ? initial : "", text16, max_length + 1);
    to_utf16(title ? title : "", title16, 128);
    int user = -1;
    sceUserServiceGetInitialUser(&user);
    OrbisImeDialogSetting p;
    memset(&p, 0, sizeof p);
    p.userId = (uint32_t)user;
    p.type = type == IME_NUMBER ? ORBIS_TYPE_NUMBER : type == IME_URL ? ORBIS_TYPE_TYPE_URL : ORBIS_TYPE_DEFAULT;
    p.supportedLanguages = 0;
    p.enterLabel = ORBIS_BUTTON_LABEL_DEFAULT;
    p.inputMethod = ORBIS__DEFAULT;
    // Option 0x1: a password field (the characters hidden).
    p.option = type == IME_PASSWORD ? 0x1u : 0u;
    p.maxTextLength = (uint32_t)max_length;
    p.inputTextBuffer = (wchar_t *)text16;
    p.posx = 1920 / 2;
    p.posy = 1080 / 2;
    p.horizontalAlignment = ORBIS_H_CENTER;
    p.verticalAlignment = ORBIS_V_CENTER;
    p.title = (const wchar_t *)title16;
    int rc = sceImeDialogInit(&p, NULL);
    if (rc < 0) {
        app_log("ime: sceImeDialogInit 0x%08x", (unsigned)rc);
        return 0;
    }
    state = IME_RUNNING;
    return 1;
}

ime_state_t ime_poll(char *out, int size)
{
    if (state != IME_RUNNING)
        return IME_IDLE;
    OrbisDialogStatus st = sceImeDialogGetStatus();
    if (st == ORBIS_DIALOG_STATUS_RUNNING)
        return IME_RUNNING;
    OrbisDialogResult r;
    memset(&r, 0, sizeof r);
    sceImeDialogGetResult(&r);
    sceImeDialogTerm();
    if (st == ORBIS_DIALOG_STATUS_STOPPED && r.endstatus == ORBIS_DIALOG_OK) {
        to_utf8(text16, result, sizeof result);
        snprintf(out, (size_t)size, "%s", result);
        state = IME_IDLE;
        return IME_DONE;
    }
    state = IME_IDLE;
    return IME_CANCELED;
}

int ime_running(void) { return state == IME_RUNNING; }

void ime_draw(gfx_screen_t screen) { (void)screen; }

void ime_shutdown(void)
{
    if (state == IME_RUNNING)
        sceImeDialogTerm();
    state = IME_IDLE;
}
