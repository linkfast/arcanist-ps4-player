// The system calls Rust's std asks for on the PS4 target (std's "zkvm" platform layer, see rust/ps4viz/src/lib.rs),
// implemented over OpenOrbis' musl and libkernel, and the clock ps4viz's timings use.
#include <orbis/libkernel.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "log.h"

static uint32_t rand_state = 0x9e3779b9u;

void sys_halt(void)
{
    app_log("ps4viz: halt");
    abort();
}

void sys_panic(const uint8_t *msg, size_t len)
{
    char text[256];
    snprintf(text, sizeof text, "ps4viz: panic: %.*s", (int)len, (const char *)msg);
    app_log("%s", text);
    abort();
}

void sys_log(const uint8_t *msg, size_t len) { app_log("ps4viz: %.*s", (int)len, (const char *)msg); }

void sys_write(uint32_t fd, const uint8_t *buf, size_t n)
{
    (void)fd;
    // Rust's eprintln!/println! arrive in pieces; whole lines are what the log wants.
    static char line[512];
    static size_t used;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == '\n' || used == sizeof line - 1) {
            line[used] = 0;
            app_log("%s", line);
            used = 0;
            if (buf[i] == '\n')
                continue;
        }
        line[used++] = (char)buf[i];
    }
}

size_t sys_read(uint32_t fd, uint8_t *buf, size_t n)
{
    (void)fd;
    (void)buf;
    (void)n;
    return 0;
}

void sys_output(uint32_t id, uint32_t value)
{
    (void)id;
    (void)value;
}

// Not for security: std only uses it to seed HashMap.
void sys_rand(uint32_t *out, size_t words)
{
    for (size_t i = 0; i < words; i++) {
        rand_state ^= rand_state << 13;
        rand_state ^= rand_state >> 17;
        rand_state ^= rand_state << 5;
        out[i] = rand_state;
    }
}

size_t sys_cycle_count(void) { return 0; }

// Microseconds the process has run (sceKernelGetProcessTime).
uint64_t ps4viz_clock_us(void) { return sceKernelGetProcessTime(); }

size_t sys_getenv(uint32_t *out, size_t nwords, const uint8_t *name, size_t len)
{
    (void)out;
    (void)nwords;
    (void)name;
    (void)len;
    return (size_t)-1; // not set
}

size_t sys_argc(void) { return 0; }

size_t sys_argv(uint32_t *out, size_t nwords, size_t index)
{
    (void)out;
    (void)nwords;
    (void)index;
    return 0;
}

uint32_t *sys_alloc_words(size_t nwords) { return aligned_alloc(8, (nwords * 4 + 7) & ~(size_t)7); }

uint8_t *sys_alloc_aligned(size_t bytes, size_t align)
{
    size_t a = align < 16 ? 16 : align;
    return aligned_alloc(a, (bytes + a - 1) & ~(a - 1));
}

void sys_sha_compress(void *out, const void *in, const void *a, const void *b)
{
    (void)out; (void)in; (void)a; (void)b;
    sys_panic((const uint8_t *)"sha unsupported", 15);
}

void sys_sha_buffer(void *out, const void *in, const uint8_t *buf, uint32_t count)
{
    (void)out; (void)in; (void)buf; (void)count;
    sys_panic((const uint8_t *)"sha unsupported", 15);
}
