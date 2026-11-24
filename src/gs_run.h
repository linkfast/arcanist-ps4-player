// PRO'VIZ's GS lists (proviz::gs, through rust/ps4viz) drawn with the GPU (src/gpu.c): HighPulse and U4 EX as
// triangles into the screen and the show's own pictures.
#pragma once
#include "gpu.h"
#include "ps4viz.h"

#define GS_MAX_TARGETS 16

typedef struct {
    GpuImage targets[GS_MAX_TARGETS];
    uint32_t target_count;
} GsRun;

// The show's own pictures (ps4viz_viz_targets), made once.
int gs_run_init(GsRun *run, const ps4viz_target_t *targets, uint32_t count);
// One frame of the show into `screen` (between gpu_begin_frame and gpu_end_frame), `previous` the frame shown last.
void gs_run_frame(GsRun *run, const ps4viz_frame_t *frame, GpuImage *screen, GpuImage *previous);
