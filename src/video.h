// The screen: 1920x1080 display buffers in GPU-visible direct memory, registered with sceVideoOut, flipped on vsync.
#pragma once
#include <stdint.h>

#define VIDEO_W 1920
#define VIDEO_H 1080
#define VIDEO_BUFFERS 2

typedef struct {
    int handle;
    void *buffer[VIDEO_BUFFERS];
    uint64_t buffer_gpu[VIDEO_BUFFERS];
    int current;
    uint64_t frame;
} Video;

int video_open(Video *v);
// Shows buffer `v->current` on the next vsync and moves to the other buffer, waiting until it is no longer on screen.
void video_flip(Video *v);
// Until the flip with argument `frame` is on screen.
void video_wait_flip(Video *v, uint64_t frame);
// Until buffer `index` is no longer on screen (or about to be).
void video_wait_buffer(Video *v, int index);
// GPU-visible memory (garlic, write-combined): `align` a power of two, 64 KiB at least.
void *video_alloc(uint64_t size, uint64_t align);
