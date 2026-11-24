#include "job.h"

#include <pthread.h>

// HTTP and JSON want a deep-ish stack.
#define STACK (512 * 1024)

static volatile int busy;

typedef struct {
    job_fn fn;
    void *ctx;
} start_t;

static start_t current;

static void *run(void *arg)
{
    start_t *s = arg;
    s->fn(s->ctx);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    return NULL;
}

int job_start(job_fn fn, void *ctx)
{
    if (__atomic_load_n(&busy, __ATOMIC_ACQUIRE))
        return 0;
    busy = 1;
    current.fn = fn;
    current.ctx = ctx;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, STACK);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    int ok = pthread_create(&t, &attr, run, &current) == 0;
    pthread_attr_destroy(&attr);
    if (!ok)
        busy = 0;
    return ok;
}

int job_busy(void)
{
    return __atomic_load_n(&busy, __ATOMIC_ACQUIRE);
}
