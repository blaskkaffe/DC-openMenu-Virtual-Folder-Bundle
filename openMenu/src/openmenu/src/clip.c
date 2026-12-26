/* clip: see clip.h. */
#include "clip.h"

#include <math.h>

#define QUIET 60 /* peaks under this are the noise of the microphone itself */

float
clip_finish(int16_t* pcm, int n, int rate) {
    if (n < rate / 10) {
        return 0.0f;
    }
    int64_t sum = 0;
    for (int i = 0; i < n; i++) {
        sum += pcm[i];
    }
    const int rest = (int)(sum / n), skip = rate / 25, fade = rate / 100; /* the first 40 ms have the click of the button and of the start */
    int peak = 0;
    for (int i = skip; i < n; i++) {
        const int v = pcm[i] - rest;
        peak = v > peak ? v : -v > peak ? -v : peak;
    }
    if (peak < QUIET) {
        return 0.0f;
    }
    float gain = 28000.0f / (float)peak;
    gain = gain > 16.0f ? 16.0f : gain;
    for (int i = 0; i < n; i++) {
        float v = (float)(pcm[i] - rest) * gain;
        if (i < skip) {
            v = 0.0f;
        } else if (i < skip + fade) {
            v *= (float)(i - skip) / (float)fade;
        }
        if (n - 1 - i < fade) {
            v *= (float)(n - 1 - i) / (float)fade;
        }
        pcm[i] = (int16_t)(v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v);
    }
    return gain;
}

float
clip_level(const int16_t* pcm, int n, int at, float full) {
    enum { WINDOW = 512 }; /* 46 ms at 11025 Hz */
    at = at > n ? n : at;
    const int from = at > WINDOW ? at - WINDOW : 0, count = at - from;
    if (count < 32 || full < 1.0f) {
        return 0.0f;
    }
    float mean = 0.0f, power = 0.0f;
    for (int i = from; i < at; i++) {
        mean += (float)pcm[i];
    }
    mean /= (float)count;
    for (int i = from; i < at; i++) {
        const float v = (float)pcm[i] - mean;
        power += v * v;
    }
    const float rms = sqrtf(power / (float)count) / (full * 0.35f); /* a voice's loud parts are about a third of its peaks */
    return rms > 1.0f ? 1.0f : rms;
}

float
clip_follow(float shown, float level) {
    return level > shown ? shown + (level - shown) * 0.6f : shown + (level - shown) * 0.15f;
}
