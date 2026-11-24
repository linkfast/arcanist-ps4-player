// See audio_out.h. The port takes exactly GRAIN stereo frames per sceAudioOutOutput, which returns when the previous
// grain has started playing: that is the pacing. Music at another rate is resampled linearly (44.1 kHz → 48 kHz).
#include "audio_out.h"

#include <orbis/AudioOut.h>
#include <orbis/UserService.h>
#include <string.h>

#include "log.h"

#define OUT_RATE 48000
#define GRAIN 256

static int port = -1;
static int in_rate = 44100;
static volatile int volume = 100;
static int16_t grain[GRAIN * 2];
static int filled;
// Resampling: where we are between the last two input frames (fixed point, 1 << 16 a frame).
static uint32_t phase;
static int16_t prev_l, prev_r;
static int primed;

int audio_out_open(void)
{
    if (port >= 0)
        return 1;
    sceAudioOutInit();
    int user = 0xFF; // the system's (no user needed to play sound)
    port = sceAudioOutOpen(user, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, GRAIN, OUT_RATE, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    if (port < 0) {
        app_log("audio: sceAudioOutOpen failed 0x%08x", (unsigned)port);
        port = -1;
        return 0;
    }
    audio_out_volume(volume);
    app_log("audio: port %d, %d Hz", port, OUT_RATE);
    return 1;
}

void audio_out_rate(int rate)
{
    if (rate > 0 && rate != in_rate) {
        in_rate = rate;
        phase = 0;
        primed = 0;
    }
}

static void push_frame(int16_t l, int16_t r)
{
    grain[filled * 2] = l;
    grain[filled * 2 + 1] = r;
    if (++filled == GRAIN) {
        if (port >= 0)
            sceAudioOutOutput(port, grain);
        filled = 0;
    }
}

void audio_out_write(const int16_t *pcm, int frames)
{
    if (port < 0)
        return;
    if (in_rate == OUT_RATE) {
        for (int i = 0; i < frames; i++)
            push_frame(pcm[i * 2], pcm[i * 2 + 1]);
        return;
    }
    const uint32_t step = (uint32_t)(((uint64_t)in_rate << 16) / OUT_RATE);
    for (int i = 0; i < frames; i++) {
        int16_t l = pcm[i * 2], r = pcm[i * 2 + 1];
        if (!primed) {
            prev_l = l;
            prev_r = r;
            primed = 1;
            continue;
        }
        // Output frames between the previous input frame and this one.
        while (phase < 0x10000u) {
            int32_t f = (int32_t)phase;
            push_frame((int16_t)(prev_l + (((int32_t)(l - prev_l) * f) >> 16)),
                       (int16_t)(prev_r + (((int32_t)(r - prev_r) * f) >> 16)));
            phase += step;
        }
        phase -= 0x10000u;
        prev_l = l;
        prev_r = r;
    }
}

void audio_out_stop(void)
{
    if (port < 0)
        return;
    memset(grain, 0, sizeof grain);
    filled = 0;
    primed = 0;
    phase = 0;
    sceAudioOutOutput(port, grain);
}

void audio_out_close(void)
{
    if (port >= 0) {
        sceAudioOutOutput(port, NULL);
        sceAudioOutClose(port);
    }
    port = -1;
}

void audio_out_volume(int percent)
{
    volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    if (port < 0)
        return;
    // 32768 is full volume; one value per channel, both set (flag 0x3: left and right).
    int32_t v[2] = {32768 * volume / 100, 32768 * volume / 100};
    sceAudioOutSetVolume(port, 0x3, v);
}
