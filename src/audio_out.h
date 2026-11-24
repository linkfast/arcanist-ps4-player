// The sound: 16-bit stereo through sceAudioOut's main port (48 kHz, 256-frame grains), resampled here from the
// music's rate. Called from the player's thread only.
#ifndef AUDIO_OUT_H
#define AUDIO_OUT_H
#include <stdint.h>

int audio_out_open(void);
// The rate of what comes next (Hz): the device is opened again when it changes.
void audio_out_rate(int rate);
// `frames` stereo frames; returns when there is room for them (about this many again queued ahead).
void audio_out_write(const int16_t *pcm, int frames);
// Closes the port (leaving the app); writing then returns at once.
void audio_out_close(void);
// Silence until the next write (paused, the queue ended).
void audio_out_stop(void);

// The music's volume, 0..100 (any thread).
void audio_out_volume(int percent);

#endif
