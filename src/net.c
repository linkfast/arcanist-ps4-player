// See net.h. Plain HTTP/1.1, one connection per request ("Connection: close"), bodies by Content-Length, chunked or
// until the server closes.
#include "net.h"

#include <stddef.h>
#include <stdint.h>
#include <orbis/Net.h>
#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "autotest.h"
#include "log.h"

#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif

#define TIMEOUT_S 20L
#define USER_AGENT "ArcanistPlayerPS4/" APP_VERSION

// libSceNet's sockets: FreeBSD's sockaddr_in and option numbers.
typedef struct {
    uint8_t len;
    uint8_t family;
    uint16_t port;
    uint32_t addr;
    uint8_t zero[8];
} net_sockaddr_in;
#define NET_SOL_SOCKET 0xFFFF
#define NET_SO_SNDTIMEO 0x1005
#define NET_SO_RCVTIMEO 0x1006
#define NET_IPPROTO_TCP 6
#define NET_TCP_NODELAY 1

static int started;

int net_init(void)
{
    if (started)
        return 1;
    int rc = sceNetInit();
    if (rc < 0)
        app_log("net: sceNetInit 0x%08x", rc);
    started = 1;
    return 1;
}

// ── URLs and addresses ──────────────────────────────────────────────────────────────────────────────────────────────

typedef struct {
    char host[256];
    int port;
    char path[2048];
} url_t;

static int parse_url(const char *url, url_t *u, char *err, size_t errlen)
{
    memset(u, 0, sizeof *u);
    const char *p;
    if (!strncasecmp(url, "http://", 7)) {
        p = url + 7;
        u->port = 80;
    } else if (!strncasecmp(url, "https://", 8)) {
        snprintf(err, errlen, "HTTPS isn't supported yet");
        return 0;
    } else {
        snprintf(err, errlen, "not an http:// address");
        return 0;
    }
    size_t hl = strcspn(p, ":/?#");
    if (hl == 0 || hl >= sizeof u->host) {
        snprintf(err, errlen, "bad address");
        return 0;
    }
    memcpy(u->host, p, hl);
    p += hl;
    if (*p == ':') {
        u->port = atoi(p + 1);
        p += 1 + strspn(p + 1, "0123456789");
    }
    if (*p == '/')
        snprintf(u->path, sizeof u->path, "%s", p);
    else
        snprintf(u->path, sizeof u->path, "/%s", p);
    char *hash = strchr(u->path, '#');
    if (hash)
        *hash = 0;
    return u->port > 0 && u->port < 65536;
}

static int resolve(const char *host, uint32_t *addr, char *err, size_t errlen)
{
    if (sceNetInetPton(ORBIS_NET_AF_INET, host, addr) == 1)
        return 1;
    OrbisNetId r = sceNetResolverCreate("arcanist dns", 0, 0);
    if (r < 0) {
        snprintf(err, errlen, "no resolver (0x%08x)", (unsigned)r);
        return 0;
    }
    OrbisNetInAddr in;
    int rc = sceNetResolverStartNtoa(r, host, &in, 5 * 1000 * 1000, 2, 0);
    sceNetResolverDestroy(r);
    if (rc < 0) {
        snprintf(err, errlen, "can't find %s (0x%08x)", host, (unsigned)rc);
        return 0;
    }
    memcpy(addr, &in, 4);
    return 1;
}

static int connect_to(const url_t *u, long seconds, char *err, size_t errlen)
{
    uint32_t addr;
    if (!resolve(u->host, &addr, err, errlen))
        return -1;
    int s = sceNetSocket("arcanist http", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_STREAM, 0);
    if (s < 0) {
        snprintf(err, errlen, "no socket (0x%08x)", (unsigned)s);
        return -1;
    }
    int us = (int)(seconds * 1000000L);
    sceNetSetsockopt(s, NET_SOL_SOCKET, NET_SO_RCVTIMEO, &us, sizeof us);
    sceNetSetsockopt(s, NET_SOL_SOCKET, NET_SO_SNDTIMEO, &us, sizeof us);
    int one = 1;
    sceNetSetsockopt(s, NET_IPPROTO_TCP, NET_TCP_NODELAY, &one, sizeof one);
    net_sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.len = sizeof sa;
    sa.family = ORBIS_NET_AF_INET;
    sa.port = sceNetHtons((uint16_t)u->port);
    sa.addr = addr;
    int rc = sceNetConnect(s, (const OrbisNetSockaddr *)&sa, sizeof sa);
    if (rc < 0) {
        snprintf(err, errlen, "can't connect to %s:%d (0x%08x)", u->host, u->port, (unsigned)rc);
        sceNetSocketClose(s);
        return -1;
    }
    return s;
}

static int send_all(int s, const void *data, size_t len)
{
    const char *p = data;
    while (len) {
        int n = sceNetSend(s, p, len, 0);
        if (n <= 0)
            return 0;
        p += n;
        len -= (size_t)n;
    }
    return 1;
}

// ── Reading the answer ──────────────────────────────────────────────────────────────────────────────────────────────

typedef struct {
    int s;
    char buf[64 * 1024];
    size_t at, len;
    int closed;
    const net_sink_t *sink;
} reader_t;

static int fill(reader_t *r)
{
    if (r->closed)
        return 0;
    if (r->sink && r->sink->cancelled && r->sink->cancelled(r->sink->user))
        return -1;
    int n = sceNetRecv(r->s, r->buf, sizeof r->buf, 0);
    if (n == 0) {
        r->closed = 1;
        return 0;
    }
    if (n < 0)
        return -1;
    r->at = 0;
    r->len = (size_t)n;
    return 1;
}

// A line without its CR LF; false at the end or on an error.
static int read_line(reader_t *r, char *line, size_t size)
{
    size_t n = 0;
    for (;;) {
        if (r->at >= r->len && fill(r) <= 0)
            return 0;
        char c = r->buf[r->at++];
        if (c == '\n') {
            if (n && line[n - 1] == '\r')
                n--;
            line[n] = 0;
            return 1;
        }
        if (n + 1 < size)
            line[n++] = c;
    }
}

// `want` bytes of the body (SIZE_MAX: until the server closes) to the sink. 1 when all came, 0 stopped by the sink,
// -1 a network error.
static int read_body(reader_t *r, size_t want)
{
    while (want) {
        if (r->at >= r->len) {
            int f = fill(r);
            if (f == 0)
                return want == SIZE_MAX ? 1 : -1;
            if (f < 0)
                return -1;
        }
        size_t k = r->len - r->at;
        if (k > want)
            k = want;
        if (r->sink && r->sink->on_data && r->sink->on_data(r->buf + r->at, k, r->sink->user) != k)
            return 0;
        r->at += k;
        if (want != SIZE_MAX)
            want -= k;
    }
    return 1;
}

int net_fetch(const char *method, const char *url, const char *const *headers, const char *body, size_t body_len,
              long idle_seconds, const net_sink_t *sink, long *status, char *err, size_t errlen)
{
    char where[2300];
    snprintf(where, sizeof where, "%s", url);
    if (status)
        *status = 0;
    static __thread reader_t *reader;
    if (!reader && !(reader = malloc(sizeof *reader))) {
        snprintf(err, errlen, "out of memory");
        return 0;
    }
    reader_t *r = reader;
    for (int hop = 0; hop < 4; hop++) {
        url_t u;
        if (!parse_url(where, &u, err, errlen))
            return 0;
        int s = connect_to(&u, idle_seconds, err, errlen);
        if (s < 0)
            return 0;
        // The request.
        char head[6144];
        int n = snprintf(head, sizeof head, "%s %s HTTP/1.1\r\nHost: %s", method, u.path, u.host);
        if (u.port != 80)
            n += snprintf(head + n, sizeof head - (size_t)n, ":%d", u.port);
        n += snprintf(head + n, sizeof head - (size_t)n,
                      "\r\nUser-Agent: " USER_AGENT "\r\nConnection: close\r\nAccept-Encoding: identity\r\n");
        for (int i = 0; headers && headers[i]; i++)
            n += snprintf(head + n, sizeof head - (size_t)n, "%s\r\n", headers[i]);
        if (body || !strcmp(method, "POST") || !strcmp(method, "PUT") || !strcmp(method, "PATCH"))
            n += snprintf(head + n, sizeof head - (size_t)n, "Content-Length: %zu\r\n", body ? body_len : 0);
        n += snprintf(head + n, sizeof head - (size_t)n, "\r\n");
        if (n >= (int)sizeof head) {
            snprintf(err, errlen, "request too long");
            sceNetSocketClose(s);
            return 0;
        }
        if (!send_all(s, head, (size_t)n) || (body && body_len && !send_all(s, body, body_len))) {
            snprintf(err, errlen, "can't send to %s", u.host);
            sceNetSocketClose(s);
            return 0;
        }
        // Status and headers.
        memset(r, 0, offsetof(reader_t, buf));
        r->s = s;
        r->at = r->len = 0;
        r->closed = 0;
        r->sink = sink;
        char line[4096];
        long code = 0;
        int got_status = 0;
        while (!got_status) {
            if (!read_line(r, line, sizeof line)) {
                snprintf(err, errlen, "no answer from %s", u.host);
                sceNetSocketClose(s);
                return 0;
            }
            if (!strncmp(line, "HTTP/", 5)) {
                code = strtol(line + 8, NULL, 10);
                // 1xx: another status follows.
                got_status = code >= 200;
            }
        }
        if (sink && sink->on_header)
            sink->on_header(line, strlen(line), sink->user);
        size_t length = SIZE_MAX;
        int chunked = 0;
        char location[2300] = "";
        while (read_line(r, line, sizeof line) && line[0]) {
            if (!strncasecmp(line, "Content-Length:", 15))
                length = (size_t)strtoull(line + 15, NULL, 10);
            else if (!strncasecmp(line, "Transfer-Encoding:", 18) && (strstr(line + 18, "chunked") || strstr(line + 18, "Chunked")))
                chunked = 1;
            else if (!strncasecmp(line, "Location:", 9))
                snprintf(location, sizeof location, "%s", line + 9 + strspn(line + 9, " "));
            if (sink && sink->on_header)
                sink->on_header(line, strlen(line), sink->user);
        }
        if (code >= 300 && code < 400 && location[0] && hop < 3) {
            sceNetSocketClose(s);
            if (location[0] == '/') {
                // Same server, another path.
                char base[300];
                snprintf(base, sizeof base, "http://%s:%d", u.host, u.port);
                snprintf(where, sizeof where, "%s%s", base, location);
            } else {
                snprintf(where, sizeof where, "%s", location);
            }
            continue;
        }
        if (status)
            *status = code;
        int ok = 1;
        if (!strcmp(method, "HEAD") || code == 204 || code == 304) {
            // No body.
        } else if (chunked) {
            for (;;) {
                if (!read_line(r, line, sizeof line)) {
                    ok = -1;
                    break;
                }
                size_t size = (size_t)strtoull(line, NULL, 16);
                if (size == 0) {
                    while (read_line(r, line, sizeof line) && line[0]) {
                    }
                    break;
                }
                ok = read_body(r, size);
                if (ok <= 0)
                    break;
                read_line(r, line, sizeof line); // the chunk's CR LF
            }
        } else {
            ok = read_body(r, length);
        }
        sceNetSocketClose(s);
        if (ok < 0) {
            snprintf(err, errlen, "the connection to %s broke", u.host);
            return 0;
        }
        if (ok == 0) {
            snprintf(err, errlen, "stopped");
            return 0;
        }
        return 1;
    }
    snprintf(err, errlen, "too many redirects");
    return 0;
}

// ── Whole answers ───────────────────────────────────────────────────────────────────────────────────────────────────

typedef struct {
    char *data;
    size_t length, capacity;
} buffer_t;

static size_t to_buffer(const void *p, size_t add, void *user)
{
    buffer_t *b = user;
    if (b->length + add + 1 > b->capacity) {
        size_t cap = b->capacity ? b->capacity : 4096;
        while (cap < b->length + add + 1)
            cap *= 2;
        char *d = realloc(b->data, cap);
        if (!d)
            return 0;
        b->data = d;
        b->capacity = cap;
    }
    memcpy(b->data + b->length, p, add);
    b->length += add;
    b->data[b->length] = 0;
    return add;
}

static void header_log(const char *line, size_t len, void *user)
{
    (void)user;
    if (autotest_active())
        app_printf("http: < %.*s", (int)len, line);
}

int http_request(const char *method, const char *url, const char *json, const char *bearer, http_response_t *out)
{
    return http_request_within(method, url, json, bearer, TIMEOUT_S, out);
}

int http_request_within(const char *method, const char *url, const char *json, const char *bearer, long seconds,
                        http_response_t *out)
{
    memset(out, 0, sizeof *out);
    buffer_t b = {0};
    char auth[2200];
    const char *headers[4];
    int h = 0;
    headers[h++] = "Accept: application/json";
    if (json)
        headers[h++] = "Content-Type: application/json";
    if (bearer) {
        snprintf(auth, sizeof auth, "Authorization: Bearer %s", bearer);
        headers[h++] = auth;
    }
    headers[h] = NULL;
    net_sink_t sink = {header_log, to_buffer, NULL, &b};
    int ok = net_fetch(method, url, headers, json, json ? strlen(json) : 0, seconds, &sink, &out->status, out->error,
                       sizeof out->error);
    out->body = b.data ? b.data : calloc(1, 1);
    out->length = b.length;
    return ok;
}

void http_free(http_response_t *r)
{
    free(r->body);
    r->body = NULL;
}
