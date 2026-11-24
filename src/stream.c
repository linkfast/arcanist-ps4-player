#include "sync.h"
#include "stream.h"

#include "autotest.h"

#include "net.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif

// Memory in pieces, never moved: the decoder reads while the download writes.
#define CHUNK (256 * 1024)
#define MAX_CHUNKS 256

struct stream {
    pthread_mutex_t lock;
    pthread_cond_t more;
    pthread_t thread;
    char url[700];
    size_t limit;
    unsigned char *chunks[MAX_CHUNKS];
    size_t received, total;
    int state; // 0 downloading, 1 done, -1 failed
    int cancelled;
    long status;
    char err[128];
};

static size_t on_data(void *p, size_t size, size_t n, void *user)
{
    stream_t *s = user;
    size_t add = size * n, done = 0;
    while (done < add) {
        pthread_mutex_lock(&s->lock);
        size_t at = s->received;
        int cancelled = s->cancelled;
        pthread_mutex_unlock(&s->lock);
        if (cancelled)
            return 0;
        if (at + (add - done) > s->limit || at / CHUNK >= MAX_CHUNKS) {
            snprintf(s->err, sizeof s->err, "too big");
            return 0;
        }
        size_t c = at / CHUNK, off = at % CHUNK;
        if (!s->chunks[c]) {
            s->chunks[c] = malloc(CHUNK);
            if (!s->chunks[c]) {
                snprintf(s->err, sizeof s->err, "out of memory");
                return 0;
            }
        }
        size_t k = CHUNK - off < add - done ? CHUNK - off : add - done;
        memcpy(s->chunks[c] + off, (unsigned char *)p + done, k);
        done += k;
        pthread_mutex_lock(&s->lock);
        s->received += k;
        pthread_cond_broadcast(&s->more);
        pthread_mutex_unlock(&s->lock);
    }
    return add;
}

static size_t on_header(char *line, size_t size, size_t n, void *user)
{
    stream_t *s = user;
    size_t len = size * n;
    if (len > 5 && !strncmp(line, "HTTP/", 5))
        autotest_trace("download: %.*s", (int)(len > 2 ? len - 2 : len), line);
    // The size, so the decoders can seek from the end; a new status line (a redirect) starts over.
    if (len > 15 && !strncasecmp(line, "Content-Length:", 15)) {
        pthread_mutex_lock(&s->lock);
        s->total = (size_t)strtoull(line + 15, NULL, 10);
        pthread_mutex_unlock(&s->lock);
    } else if (len > 5 && !strncmp(line, "HTTP/", 5)) {
        pthread_mutex_lock(&s->lock);
        s->total = 0;
        pthread_mutex_unlock(&s->lock);
    }
    return len;
}

static int is_cancelled(void *user)
{
    stream_t *s = user;
    pthread_mutex_lock(&s->lock);
    int c = s->cancelled;
    pthread_mutex_unlock(&s->lock);
    return c;
}

static void header_line(const char *line, size_t len, void *user) { on_header((char *)line, 1, len, user); }

static size_t data_in(const void *p, size_t len, void *user) { return on_data((void *)p, 1, len, user); }

// A file on the memory card: read into the same pieces (quickly), as if it downloaded.
static void read_file(stream_t *s)
{
    FILE *f = fopen(s->url + 5, "rb");
    int ok = f != NULL;
    if (f) {
        static char buf[64 * 1024];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0)
            if (on_data(buf, 1, n, s) != n) {
                ok = 0;
                break;
            }
        fclose(f);
    }
    pthread_mutex_lock(&s->lock);
    s->state = ok ? 1 : -1;
    if (ok)
        s->total = s->received;
    else if (!s->err[0])
        snprintf(s->err, sizeof s->err, "unreadable file");
    pthread_cond_broadcast(&s->more);
    pthread_mutex_unlock(&s->lock);
}

static void *download(void *arg)
{
    stream_t *s = arg;
    if (!strncmp(s->url, "file:", 5)) {
        read_file(s);
        return NULL;
    }
    // The address without its query (a signed token).
    autotest_trace("download: start %.*s", (int)strcspn(s->url, "?"), s->url);
    long status = 0;
    char err[160] = "";
    net_sink_t sink = {header_line, data_in, is_cancelled, s};
    // A slow server (converting) may pause; a dead one is given up after a while.
    int ok = net_fetch("GET", s->url, NULL, NULL, 0, 30, &sink, &status, err, sizeof err);
    autotest_trace("download: ended %d (%ld)", ok, status);
    if (ok && (status < 200 || status >= 300)) {
        ok = 0;
        snprintf(err, sizeof err, "HTTP %ld", status);
    }
    pthread_mutex_lock(&s->lock);
    s->status = status;
    if (ok) {
        s->state = 1;
        s->total = s->received;
    } else {
        s->state = -1;
        if (!s->err[0])
            snprintf(s->err, sizeof s->err, "%s", err);
    }
    pthread_cond_broadcast(&s->more);
    pthread_mutex_unlock(&s->lock);
    return NULL;
}

stream_t *stream_open(const char *url, size_t limit)
{
    stream_t *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    pthread_mutex_init(&s->lock, NULL);
    pthread_cond_init(&s->more, NULL);
    snprintf(s->url, sizeof s->url, "%s", url);
    s->limit = limit;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    int ok = pthread_create(&s->thread, &attr, download, s) == 0;
    pthread_attr_destroy(&attr);
    if (!ok) {
        s->state = -1;
        snprintf(s->err, sizeof s->err, "no thread");
        s->thread = 0;
    }
    return s;
}

void stream_cancel(stream_t *s)
{
    pthread_mutex_lock(&s->lock);
    s->cancelled = 1;
    pthread_cond_broadcast(&s->more);
    pthread_mutex_unlock(&s->lock);
}

void stream_close(stream_t *s)
{
    if (!s)
        return;
    stream_cancel(s);
    autotest_trace("stream_close: joining (state %d, %u bytes)", s->state, (unsigned)s->received);
    if (s->thread)
        pthread_join(s->thread, NULL);
    autotest_trace("stream_close: joined");
    for (int i = 0; i < MAX_CHUNKS; i++)
        free(s->chunks[i]);
    pthread_cond_destroy(&s->more);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

size_t stream_read(stream_t *s, size_t pos, void *out, size_t n)
{
    size_t done = 0;
    while (done < n) {
        pthread_mutex_lock(&s->lock);
        while (s->received <= pos + done && s->state == 0 && !s->cancelled)
            cond_wait_ms(&s->more, &s->lock, 50);
        size_t have = s->received;
        pthread_mutex_unlock(&s->lock);
        if (have <= pos + done)
            break;
        size_t at = pos + done, c = at / CHUNK, off = at % CHUNK;
        size_t k = have - at;
        if (k > CHUNK - off)
            k = CHUNK - off;
        if (k > n - done)
            k = n - done;
        memcpy((unsigned char *)out + done, s->chunks[c] + off, k);
        done += k;
    }
    return done;
}

size_t stream_received(stream_t *s)
{
    pthread_mutex_lock(&s->lock);
    size_t r = s->received;
    pthread_mutex_unlock(&s->lock);
    return r;
}

size_t stream_total(stream_t *s)
{
    pthread_mutex_lock(&s->lock);
    size_t r = s->total;
    pthread_mutex_unlock(&s->lock);
    return r;
}

int stream_state(stream_t *s, long *status, char *err, size_t errlen)
{
    pthread_mutex_lock(&s->lock);
    int st = s->state;
    if (status)
        *status = s->status;
    if (err)
        snprintf(err, errlen, "%s", s->err);
    pthread_mutex_unlock(&s->lock);
    return st;
}
