// Arcanist Player for PS4: start-up.
#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gpu.h"
#include "gs_run.h"
#include "log.h"
#include "ps4viz.h"
#include "video.h"

static void hang(void)
{
    for (;;)
        sceKernelUsleep(1000000);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    app_log_init();
    app_log("Arcanist Player for PS4 " APP_VERSION);

    Ps4vizSelfTest t;
    ps4viz_self_test(&t);
    app_log("ps4: frames %u beats %u period %.4f bass %.4f mid %.4f treble %.4f level %.4f energy %.4f spectrum %.1f "
            "analysis %u us (worst %u us)",
            t.frames, t.beats, t.period, t.bass, t.mid, t.treble, t.level, t.energy, t.spectrum, t.analysis_us,
            t.worst_frame_us);

    static Video video;
    if (video_open(&video) != 0 || gpu_init(&video) != 0)
        hang();

    // The demo: U4 EX's rotation (HighPulse with SHOW_PULSE), listening to the self-test's signal.
    uint32_t show = PS4VIZ_SHOW_U4EX;
#ifdef SHOW_PULSE
    show = PS4VIZ_SHOW_PULSE;
#endif
    ps4viz_viz_t *viz = ps4viz_viz_new(VIDEO_W, VIDEO_H, 16.0f / 9.0f, 0x2545f491u, show, -1);
    uint32_t ntargets = 0;
    const ps4viz_target_t *targets = ps4viz_viz_targets(viz, &ntargets);
    static GsRun run;
    if (gs_run_init(&run, targets, ntargets) != 0)
        app_log("gs: no room for the show's pictures");

    const char *last = "";
    for (uint32_t f = 0;; f++) {
        ps4viz_viz_listen(viz, NULL, 0);
        ps4viz_frame_t frame;
        uint64_t t0 = sceKernelGetProcessTime();
        ps4viz_viz_frame(viz, 1.0f / 60, &frame);
        uint64_t t1 = sceKernelGetProcessTime();
        gpu_begin_frame();
        gs_run_frame(&run, &frame, gpu_screen(), gpu_previous());
        uint64_t t2 = sceKernelGetProcessTime();
        gpu_end_frame();
        const char *name = ps4viz_viz_name(viz);
        if (strcmp(name, last) != 0 || f % 600 == 0) {
            app_log("frame %u: %s, %u vertices, show %llu us, commands %llu us", f, name, frame.vertex_count,
                    (unsigned long long)(t1 - t0), (unsigned long long)(t2 - t1));
            last = name;
        }
    }
}
