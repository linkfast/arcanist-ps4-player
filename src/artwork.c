#include "log.h"
#include "sync.h"
#include "artwork.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arcanist.h"
#include "net.h"
#include "offline.h"

// Pictures kept: the screen's (a list shows a dozen) and some to scroll back to.
#define SLOTS 96
// Asked longer ago than this many frames: not downloaded any more (scrolled past).
#define STALE_FRAMES 30
// Pictures made a frame (decoding takes a few milliseconds each).
#define DECODES_PER_FRAME 2

typedef enum { A_FREE, A_WANTED, A_LOADING, A_FETCHED, A_READY, A_NONE } art_state_t;

typedef struct {
    art_state_t state;
    char id[40];
    int size;
    unsigned used; // frame last asked
    gfx_texture *tex;
    unsigned char *bytes;
    size_t length;
} slot_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static slot_t slots[SLOTS];
static unsigned frame;
static unsigned epoch; // up on art_clear: downloads from before are dropped

static void *worker(void *unused)
{
    (void)unused;
    app_thread_enter();
    for (;;) {
        pthread_mutex_lock(&lock);
        int pick;
        for (;;) {
            if (app_quitting) {
                pthread_mutex_unlock(&lock);
                app_thread_leave();
                return NULL;
            }
            pick = -1;
            for (int i = 0; i < SLOTS; i++)
                if (slots[i].state == A_WANTED && frame - slots[i].used <= STALE_FRAMES && (pick < 0 || slots[i].used > slots[pick].used))
                    pick = i;
            if (pick >= 0)
                break;
            cond_wait_ms(&wake, &lock, 50);
        }
        slot_t *s = &slots[pick];
        s->state = A_LOADING;
        char id[40];
        int size = s->size;
        unsigned my_epoch = epoch;
        snprintf(id, sizeof id, "%s", s->id);
        pthread_mutex_unlock(&lock);

        char path[120], url[400];
        http_response_t r;
        int ok;
        memset(&r, 0, sizeof r);
        if (offline_art_file(id, size, path, sizeof path)) {
            // Downloaded with its music: from the card.
            FILE *f = fopen(path, "rb");
            ok = 0;
            if (f) {
                fseek(f, 0, SEEK_END);
                long n = ftell(f);
                fseek(f, 0, SEEK_SET);
                r.body = n > 8 ? malloc((size_t)n) : NULL;
                if (r.body && fread(r.body, 1, (size_t)n, f) == (size_t)n) {
                    r.length = (size_t)n;
                    r.status = 200;
                    ok = 1;
                }
                fclose(f);
            }
        } else {
            snprintf(path, sizeof path, "/rest/v1/artwork/%s?size=%d", id, size);
            arc_url(path, url, sizeof url);
            ok = http_request_within("GET", url, NULL, NULL, 15, &r) && r.status == 200 && r.length > 8;
        }

        pthread_mutex_lock(&lock);
        // Still the same slot (not reused or cleared meanwhile)?
        if (epoch == my_epoch && s->state == A_LOADING && !strcmp(s->id, id) && s->size == size) {
            if (ok) {
                s->bytes = (unsigned char *)r.body;
                s->length = r.length;
                r.body = NULL;
                s->state = A_FETCHED;
            } else {
                s->state = A_NONE;
            }
        }
        pthread_mutex_unlock(&lock);
        http_free(&r);
    }
    return NULL;
}

void art_init(void)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    pthread_create(&t, &attr, worker, NULL);
    pthread_attr_destroy(&attr);
}

static void release(slot_t *s)
{
    if (s->tex)
        gfx_texture_free(s->tex);
    free(s->bytes);
    memset(s, 0, sizeof(*s));
}

void art_frame(void)
{
    pthread_mutex_lock(&lock);
    frame++;
    int made = 0;
    for (int i = 0; i < SLOTS && made < DECODES_PER_FRAME; i++) {
        slot_t *s = &slots[i];
        if (s->state != A_FETCHED)
            continue;
        const unsigned char *b = s->bytes;
        (void)b;
        s->tex = gfx_texture_load(b, (int)s->length);
        free(s->bytes);
        s->bytes = NULL;
        s->state = s->tex ? A_READY : A_NONE;
        made++;
    }
    pthread_mutex_unlock(&lock);
}

gfx_texture *art_get(const char *id, int size)
{
    if (!id || !id[0])
        return NULL;
    pthread_mutex_lock(&lock);
    slot_t *s = NULL, *free_slot = NULL, *oldest = NULL;
    for (int i = 0; i < SLOTS; i++) {
        slot_t *c = &slots[i];
        if (c->state == A_FREE) {
            if (!free_slot)
                free_slot = c;
            continue;
        }
        if (c->size == size && !strcmp(c->id, id)) {
            s = c;
            break;
        }
        // Reusable: not being downloaded, not shown in the last frames.
        if (c->state != A_LOADING && frame - c->used > 2 && (!oldest || c->used < oldest->used))
            oldest = c;
    }
    if (!s) {
        s = free_slot ? free_slot : oldest;
        if (!s) {
            pthread_mutex_unlock(&lock);
            return NULL;
        }
        release(s);
        s->state = A_WANTED;
        snprintf(s->id, sizeof s->id, "%s", id);
        s->size = size;
        pthread_cond_signal(&wake);
    }
    s->used = frame;
    gfx_texture *t = s->state == A_READY ? s->tex : NULL;
    pthread_mutex_unlock(&lock);
    return t;
}

void art_clear(void)
{
    pthread_mutex_lock(&lock);
    epoch++;
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].state != A_LOADING)
            release(&slots[i]);
        else
            slots[i].state = A_NONE;
    pthread_mutex_unlock(&lock);
}
