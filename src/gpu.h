// The GPU, driven directly through libSceGnmDriver: our own PM4 command buffer each frame, our own GCN shaders
// (src/shaders, assembled with LLVM), no Sony library or shader compiler. One pipeline: triangles of `GpuVertex`
// (the layout of proviz::gs::Vertex), textured by a picture (or a white texel), blended four ways — what the UI and
// PRO'VIZ's GS lists both need. Everything is drawn into a `GpuImage`: a screen buffer, or a picture of its own.
#pragma once
#include <stdint.h>

#include "video.h"

typedef struct {
    float x, y; // pixels of the target
    float u, v; // pixels of the source
    uint8_t rgba[4];
} GpuVertex;

typedef struct {
    void *mem;
    uint32_t width, height, pitch; // pitch in pixels (a multiple of 64)
    // Bytes in memory as B, G, R, A (the screen's format) instead of R, G, B, A.
    int bgra;
    // Sampled at the nearest texel instead of bilinear (QR codes).
    int nearest;
} GpuImage;

enum { GPU_OPAQUE = 0, GPU_ADD = 1, GPU_ALPHA = 2, GPU_SUBTRACT = 3, GPU_PREMULTIPLIED = 4 };

int gpu_init(Video *video);
// GPU memory from the app's own heap (one direct-memory block, write-combined): `align` a power of two. Free with
// gpu_mem_free once the GPU is done with it (after gpu_end_frame).
void *gpu_mem_alloc(uint64_t size, uint64_t align);
void gpu_mem_free(void *p);
// Pixels outside this rectangle of the target are left alone, until gpu_scissor_off (or the next gpu_target).
void gpu_scissor(int x, int y, int w, int h);
void gpu_scissor_off(void);
// A picture in GPU memory, `width` x `height` RGBA8 (zeroed); gpu_image_free gives it back.
int gpu_image_create(GpuImage *img, uint32_t width, uint32_t height);
void gpu_image_free(GpuImage *img);
// The screen buffer being drawn this frame, and the one shown last (for feedback).
GpuImage *gpu_screen(void);
GpuImage *gpu_previous(void);

void gpu_begin_frame(void);
// For PRO'VIZ's GNM backend (src/gnm_host.c): room in the frame's command buffer, memory for this frame in the 4 GiB window
// its programs' pointers reach, and the pipeline set back as these draws want it after its own draws.
uint32_t *gpu_commands(uint32_t n);
void *gpu_arena(uint32_t bytes, uint32_t align);
void gpu_restore_state(void);
// Room for `n` vertices in this frame's memory; `*first` is the first one's index for gpu_draw.
GpuVertex *gpu_vertices(uint32_t n, uint32_t *first);
// Following draws go into `target`.
void gpu_target(GpuImage *target);
// Draws `count` vertices (triangles) from `first`, textured by `source` (NULL: untextured), blended with `blend`.
// `color_scale` multiplies the vertex color (0..255): 1/255 for plain colors, 1/128 for the GS's modulate.
void gpu_draw(const GpuImage *source, int blend, float color_scale, float alpha_scale, uint32_t first, uint32_t count);
void gpu_clear(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
// What was drawn into a target becomes readable as a source (caches written back and invalidated).
void gpu_barrier(void);
// Sends the frame to the GPU and shows it on the next vsync; waits until it is on screen.
void gpu_end_frame(void);
