#include "video.h"

#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <string.h>

#include "log.h"

#define WC_GARLIC 3
#define PROT_CPU_GPU_RW 0x33

static OrbisKernelEqueue flip_queue;
// The video out's per-buffer labels: 1 while a buffer is (to be) on screen, back to 0 once the next flip took over.
static volatile uint64_t *labels;

void *video_alloc(uint64_t size, uint64_t align)
{
    if (align < 0x10000)
        align = 0x10000;
    size = (size + align - 1) & ~(align - 1);
    off_t phys = 0;
    int rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, align, WC_GARLIC, &phys);
    if (rc < 0) {
        app_log("video: AllocateDirectMemory(%llu) failed 0x%08x", (unsigned long long)size, rc);
        return NULL;
    }
    void *addr = NULL;
    rc = sceKernelMapDirectMemory(&addr, size, PROT_CPU_GPU_RW, 0, phys, align);
    if (rc < 0) {
        app_log("video: MapDirectMemory failed 0x%08x", rc);
        return NULL;
    }
    return addr;
}

int video_open(Video *v)
{
    memset(v, 0, sizeof *v);
    v->handle = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, 0);
    if (v->handle < 0) {
        app_log("video: sceVideoOutOpen failed 0x%08x", v->handle);
        return -1;
    }
    if (sceKernelCreateEqueue(&flip_queue, "arcanist flip") < 0 || sceVideoOutAddFlipEvent(flip_queue, v->handle, 0) < 0) {
        app_log("video: flip queue failed");
        return -1;
    }
    const uint64_t size = (uint64_t)VIDEO_W * VIDEO_H * 4;
    for (int i = 0; i < VIDEO_BUFFERS; i++) {
        v->buffer[i] = video_alloc(size, 0x200000);
        if (!v->buffer[i])
            return -1;
        v->buffer_gpu[i] = (uint64_t)(uintptr_t)v->buffer[i];
        memset(v->buffer[i], 0, size);
    }
    OrbisVideoOutBufferAttribute attr;
    // 0x80000000: A8R8G8B8 sRGB; tiling 1: linear (what our render targets write), pitch in pixels.
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, VIDEO_W, VIDEO_H, VIDEO_W);
    int rc = sceVideoOutRegisterBuffers(v->handle, 0, v->buffer, VIDEO_BUFFERS, &attr);
    if (rc != 0) {
        app_log("video: RegisterBuffers failed 0x%08x", rc);
        return -1;
    }
    sceVideoOutSetFlipRate(v->handle, 0);
    uintptr_t at = 0;
    // Declared without its arguments by the OpenOrbis header: (handle, &address), returns 16.
    int (*get_labels)(int, uintptr_t *) = (int (*)(int, uintptr_t *))sceVideoOutGetBufferLabelAddress;
    if (get_labels(v->handle, &at) >= 0 && at)
        labels = (volatile uint64_t *)at;
    app_log("video: %dx%d, %d buffers", VIDEO_W, VIDEO_H, VIDEO_BUFFERS);
    return 0;
}

void video_wait_flip(Video *v, uint64_t frame)
{
    for (int tries = 0; tries < 100; tries++) {
        OrbisVideoOutFlipStatus st;
        sceVideoOutGetFlipStatus(v->handle, &st);
        if ((uint64_t)st.flipArg >= frame)
            return;
        OrbisKernelEvent ev;
        int n;
        OrbisKernelUseconds timeout = 100000;
        sceKernelWaitEqueue(flip_queue, &ev, 1, &n, &timeout);
    }
    app_log("video: flip %llu never came", (unsigned long long)frame);
}

void video_wait_buffer(Video *v, int index)
{
    (void)v;
    // A flip's status says it happened before the buffer it replaced is let go: drawing into that buffer (and asking to
    // show it) before then puts the flips out of order (shadPS4 stops on it).
    for (int spins = 0; labels && labels[index] != 0 && spins < 20000; spins++)
        sceKernelUsleep(50);
}

void video_flip(Video *v)
{
    v->frame++;
    sceVideoOutSubmitFlip(v->handle, v->current, ORBIS_VIDEO_OUT_FLIP_VSYNC, (int64_t)v->frame);
    video_wait_flip(v, v->frame);
    v->current = (v->current + 1) % VIDEO_BUFFERS;
}
