// What the C program calls in PRO'VIZ (rust/ps4viz).
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t frames, beats;
    float bass, mid, treble, level, energy, spectrum, period;
    uint32_t analysis_us, worst_frame_us;
} Ps4vizSelfTest;

void ps4viz_self_test(Ps4vizSelfTest *out);
