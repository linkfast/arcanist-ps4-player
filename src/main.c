// Arcanist Player for PS4: start-up.
#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "log.h"
#include "ps4viz.h"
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

    for (uint32_t f = 0;; f++) {
        uint32_t *px = video.buffer[video.current];
        uint32_t c = 0xff000000u | ((f * 2) & 0xff) << 16 | 0x30 << 8 | 0x60;
        for (int i = 0; i < VIDEO_W * VIDEO_H; i++)
            px[i] = c;
        video_flip(&video);
        if (f % 120 == 0)
            app_log("frame %u", f);
    }
}
