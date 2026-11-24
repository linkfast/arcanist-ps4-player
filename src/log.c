#include "log.h"

#include <orbis/libkernel.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static int log_to_file;

void app_log_open(void)
{
    mkdir(APP_DIR, 0777);
    FILE *f = fopen(APP_DIR "/log.txt", "w");
    if (f)
        fclose(f);
    log_to_file = f != NULL;
}

void app_log(const char *fmt, ...)
{
    char line[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    unsigned ms = (unsigned)(sceKernelGetProcessTime() / 1000);
    char out[1300];
    snprintf(out, sizeof out, "%u.%03u %s\n", ms / 1000, ms % 1000, line);
    pthread_mutex_lock(&log_lock);
    sceKernelDebugOutText(0, out);
    if (log_to_file) {
        FILE *f = fopen(APP_DIR "/log.txt", "a");
        if (f) {
            fputs(out, f);
            fclose(f);
        }
    }
    pthread_mutex_unlock(&log_lock);
}

void app_log_close(void) { log_to_file = 0; }

// What the shared screens printed on the Vita (printf): a line into the log, its newline dropped.
int app_printf(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t len = strlen(line);
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        line[--len] = 0;
    app_log("%s", line);
    return n;
}

// ── The watchdog: a line in the log when the drawing loop hasn't moved for a few seconds, and where it is ─────────

volatile const char *app_stage = "start";
static volatile uint32_t frames_done;

void app_frame_done(void) { frames_done++; }

static void *watchdog(void *arg)
{
    (void)arg;
    app_thread_enter();
    uint32_t last = frames_done, still = 0, ticks = 0;
    while (!app_quitting) {
        sceKernelUsleep(100000);
        if (++ticks % 10)
            continue;
        if (frames_done != last) {
            last = frames_done;
            still = 0;
            continue;
        }
        still++;
        if (still == 3 || still % 10 == 0)
            app_log("watchdog: no frame for %u s, at \"%s\"", (unsigned)still, (const char *)app_stage);
    }
    app_thread_leave();
    return NULL;
}

void app_watchdog_start(void)
{
    pthread_t t;
    if (pthread_create(&t, NULL, watchdog, NULL) == 0)
        pthread_detach(t);
}

// ── Leaving ─────────────────────────────────────────────────────────────────────────────────────────────────────────

volatile int app_quitting;
static volatile int threads_running;

void app_thread_enter(void) { __atomic_add_fetch(&threads_running, 1, __ATOMIC_SEQ_CST); }

void app_thread_leave(void) { __atomic_sub_fetch(&threads_running, 1, __ATOMIC_SEQ_CST); }

int app_threads_end(int ms)
{
    __atomic_store_n(&app_quitting, 1, __ATOMIC_SEQ_CST);
    for (int waited = 0; waited < ms && __atomic_load_n(&threads_running, __ATOMIC_SEQ_CST) > 0; waited += 10)
        sceKernelUsleep(10000);
    return __atomic_load_n(&threads_running, __ATOMIC_SEQ_CST);
}
