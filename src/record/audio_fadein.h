#ifndef __AUDIO_FADEIN_H_
#define __AUDIO_FADEIN_H_

// Start-of-recording audio conditioning: a DC blocker and a fade-in.
//
// When the audio capture is switched on, the codec's input stage settles for
// about a tenth of a second. The first samples sit at full scale and decay
// towards zero (a DC offset that fades away), which is heard as a pop at the
// start of every clip. A one-pole high-pass filter removes that offset, and a
// short linear fade-in takes care of whatever step is left.
//
// Header only and free of any SDK dependency, so it can be tested on a host.

#include <math.h>
#include <stdint.h>

#define AUDIO_FADEIN_MS     100   // length of the fade-in
#define AUDIO_DCBLOCK_HZ    8.0f  // corner of the DC blocker (subsonic: only the offset and drift go)

typedef struct {
    int channels;      // 1 or 2, interleaved
    int fadeTotal;     // fade length, in samples per channel
    int fadePos;       // samples per channel already processed
    float r;           // DC blocker pole
    float x1[2];       // DC blocker state, per channel
    float y1[2];
} AudioFadeIn_t;

static inline void audio_fadein_init(AudioFadeIn_t *f, int sampleRate, int channels) {
    if (sampleRate < 8000 || sampleRate > 96000)
        sampleRate = 48000;
    f->channels = (channels == 2) ? 2 : 1;
    f->fadeTotal = (int)((int64_t)sampleRate * AUDIO_FADEIN_MS / 1000);
    f->fadePos = 0;
    f->r = 1.0f - (2.0f * 3.14159265f * AUDIO_DCBLOCK_HZ / (float)sampleRate);
    for (int c = 0; c < 2; c++)
        f->x1[c] = f->y1[c] = 0.0f;
}

// Processes interleaved signed 16-bit samples in place. `frames` is the number
// of samples per channel.
static inline void audio_fadein_process(AudioFadeIn_t *f, int16_t *pcm, int frames) {
    for (int i = 0; i < frames; i++) {
        float gain = 1.0f;
        if (f->fadePos < f->fadeTotal) {
            gain = (float)f->fadePos / (float)f->fadeTotal;
            f->fadePos++;
        }
        for (int c = 0; c < f->channels; c++) {
            float x = (float)pcm[i * f->channels + c];
            float y = x - f->x1[c] + f->r * f->y1[c];
            f->x1[c] = x;
            f->y1[c] = y;
            y *= gain;
            if (y > 32767.0f)
                y = 32767.0f;
            else if (y < -32768.0f)
                y = -32768.0f;
            pcm[i * f->channels + c] = (int16_t)y;
        }
    }
}

#endif
