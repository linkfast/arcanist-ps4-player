// Arcanist Player for PS4: start-up.
#include <orbis/libkernel.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "log.h"
#include "ps4viz.h"
#include "gpu.h"
#include "video.h"

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    app_log_init();
    app_log("Arcanist Player for PS4 " APP_VERSION);

    Ps4vizSelfTest t;
    ps4viz_self_test(&t);
    app_log("ps4: frames %u beats %u period %.4f bass %.4f mid %.4f treble %.4f level %.4f energy %.4f spectrum %.1f analysis %u us (worst %u us)",
            t.frames, t.beats, t.period, t.bass, t.mid, t.treble, t.level, t.energy, t.spectrum, t.analysis_us, t.worst_frame_us);

    static Video video;
    if (video_open(&video) != 0)
        for (;;)
            sceKernelUsleep(1000000);

    if (gpu_init(&video) != 0)
        for (;;)
            sceKernelUsleep(1000000);
    static GpuImage checker;
    gpu_image_create(&checker, 64, 64);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            ((uint32_t *)checker.mem)[y * checker.pitch + x] = ((x / 8 + y / 8) & 1) ? 0xFF20C0FFu : 0xFF402010u;

    for (uint32_t f = 0;; f++) {
        gpu_begin_frame();
        gpu_target(gpu_screen());
        gpu_clear(20, 24, 60, 255);
        uint32_t first;
        GpuVertex *v = gpu_vertices(3, &first);
        float t = f * 0.02f;
        v[0] = (GpuVertex){960 + 400 * cosf(t), 540 + 400 * sinf(t), 0, 0, {255, 40, 40, 255}};
        v[1] = (GpuVertex){960 + 400 * cosf(t + 2.094f), 540 + 400 * sinf(t + 2.094f), 0, 0, {40, 255, 40, 255}};
        v[2] = (GpuVertex){960 + 400 * cosf(t + 4.189f), 540 + 400 * sinf(t + 4.189f), 0, 0, {40, 40, 255, 255}};
        gpu_draw(NULL, GPU_OPAQUE, 1.0f / 255, 1.0f / 255, first, 3);
        v = gpu_vertices(6, &first);
        const float q[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
        for (int i = 0; i < 6; i++)
            v[i] = (GpuVertex){100 + q[i][0] * 256, 100 + q[i][1] * 256, q[i][0] * 64, q[i][1] * 64, {128, 128, 128, 128}};
        gpu_draw(&checker, GPU_ALPHA, 1.0f / 128, 1.0f / 128, first, 6);
        gpu_end_frame();
        if (f % 120 == 0)
            app_log("frame %u", f);
    }
}
