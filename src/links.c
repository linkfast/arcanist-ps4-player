#include "links.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CONNECT_PREFIX "arcanist://connect?"
#define P2P_PREFIX "arcanist://p2p"
#define JOIN_PATH "/admin/join"

// %XX and + decoded.
static void unescape(const char *s, size_t n, char *out, size_t size)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < size; i++) {
        if (s[i] == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            char hex[3] = { s[i + 1], s[i + 2], 0 };
            out[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            out[o++] = s[i] == '+' ? ' ' : s[i];
        }
    }
    out[o] = 0;
}

// An http(s) address with a host: scheme://host[:port][/path], without query or fragment and its trailing slashes.
static int server_url(const char *text, char *out, size_t size)
{
    if (strncasecmp(text, "http://", 7) && strncasecmp(text, "https://", 8))
        return 0;
    const char *host = strstr(text, "://") + 3;
    if (!*host || *host == '/' || *host == '?' || *host == '#')
        return 0;
    size_t n = strcspn(text, "?# \r\n\t");
    while (n > 0 && text[n - 1] == '/')
        n--;
    if (n >= size)
        return 0;
    memcpy(out, text, n);
    out[n] = 0;
    return 1;
}

// ABCD-EFGH-JKLM from whatever was there: letters and digits upper case, in fours.
static int invitation_code(const char *text, char *out, size_t size)
{
    char chars[65];
    size_t n = 0;
    for (const char *p = text; *p; p++)
        if (isalnum((unsigned char)*p)) {
            if (n == 64)
                return 0;
            chars[n++] = (char)toupper((unsigned char)*p);
        }
    if (!n)
        return 0;
    size_t o = 0;
    for (size_t i = 0; i < n && o + 2 < size; i++) {
        if (i && i % 4 == 0)
            out[o++] = '-';
        out[o++] = chars[i];
    }
    out[o] = 0;
    return 1;
}

link_kind_t link_parse(const char *text, link_t *out)
{
    memset(out, 0, sizeof(*out));
    while (*text == ' ' || *text == '\n' || *text == '\r' || *text == '\t')
        text++;
    char value[600];
    snprintf(value, sizeof value, "%s", text);
    size_t len = strlen(value);
    while (len && (value[len - 1] == ' ' || value[len - 1] == '\n' || value[len - 1] == '\r'))
        value[--len] = 0;

    if (!strncasecmp(value, P2P_PREFIX, strlen(P2P_PREFIX)))
        return out->kind = LINK_P2P;

    if (!strncasecmp(value, CONNECT_PREFIX, strlen(CONNECT_PREFIX))) {
        char url[300] = "", name[128] = "";
        for (const char *p = value + strlen(CONNECT_PREFIX); *p;) {
            size_t n = strcspn(p, "&");
            const char *eq = memchr(p, '=', n);
            if (eq) {
                size_t k = (size_t)(eq - p);
                if (k == 3 && !strncmp(p, "url", 3))
                    unescape(eq + 1, n - k - 1, url, sizeof url);
                else if (k == 4 && !strncmp(p, "name", 4))
                    unescape(eq + 1, n - k - 1, name, sizeof name);
            }
            p += n;
            if (*p == '&')
                p++;
        }
        if (!server_url(url, out->url, sizeof out->url))
            return LINK_NONE;
        snprintf(out->name, sizeof out->name, "%s", name);
        return out->kind = LINK_CONNECT;
    }

    // An invitation: …/admin/join[/]#CODE.
    const char *hash = strchr(value, '#');
    if (hash && (!strncasecmp(value, "http://", 7) || !strncasecmp(value, "https://", 8))) {
        size_t path_end = (size_t)(hash - value);
        while (path_end > 0 && value[path_end - 1] == '/')
            path_end--;
        size_t jl = strlen(JOIN_PATH);
        if (path_end >= jl && !strncasecmp(value + path_end - jl, JOIN_PATH, jl)) {
            char root[300];
            size_t n = path_end - jl;
            if (n >= sizeof root)
                return LINK_NONE;
            memcpy(root, value, n);
            root[n] = 0;
            char decoded[160];
            unescape(hash + 1, strlen(hash + 1), decoded, sizeof decoded);
            if (server_url(root, out->url, sizeof out->url) && invitation_code(decoded, out->code, sizeof out->code))
                return out->kind = LINK_INVITATION;
            return LINK_NONE;
        }
    }

    if (server_url(value, out->url, sizeof out->url))
        return out->kind = LINK_ADDRESS;
    return LINK_NONE;
}
