// Time for the screens: microseconds and milliseconds since the app started (the process's clock).
#pragma once
#include <stdint.h>

uint64_t sceKernelGetProcessTime(void);

static inline uint64_t clock_us(void) { return sceKernelGetProcessTime(); }
static inline uint64_t clock_ms(void) { return sceKernelGetProcessTime() / 1000; }
