/* clip_test: gcc -Wall -o clip_test openmenu/test/clip_test.c openmenu/src/clip.c -Iopenmenu/src -lm && ./clip_test */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "clip.h"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); bad++; } } while (0)
enum { N = 22050, RATE = 11025 };
static int16_t s[N];

int main(void) {
    /* a quiet voice (peaks 2000) in the second half, on a rest level of 700, with a loud click at the start */
    for (int i = 0; i < N; i++) s[i] = (int16_t)(700 + (i < 100 ? 20000 : 0) + (i > N / 2 ? 2000.0 * sin(i * 0.2) : 0.0));
    CHECK(clip_level(s, N, N / 2, 2000.0f) < 0.05f && clip_level(s, N, N, 2000.0f) > 0.9f);
    const float g = clip_finish(s, N, RATE);
    CHECK(g > 12.0f && g < 15.0f);
    int peak = 0;
    for (int i = 0; i < N; i++) peak = abs(s[i]) > peak ? abs(s[i]) : peak;
    CHECK(peak > 26000 && peak <= 32767 && s[0] == 0 && s[99] == 0 && abs(s[N - 1]) < 300);
    CHECK(clip_level(s, N, N, 28000.0f) > 0.9f && clip_level(s, N, N / 3, 28000.0f) < 0.1f && clip_level(s, N, 0, 28000.0f) == 0.0f && clip_level(s, N, N * 9, 28000.0f) > 0.9f);
    /* nothing, and too short */
    for (int i = 0; i < N; i++) s[i] = (int16_t)(700 + i % 20);
    CHECK(clip_finish(s, N, RATE) == 0.0f && clip_finish(s, 500, RATE) == 0.0f && clip_finish(s, 0, RATE) == 0.0f);
    for (int i = 0; i < N; i++) s[i] = i & 64 ? 32767 : -32768; /* overdriven */
    CHECK(clip_finish(s, N, RATE) < 1.0f);
    float v = 0.0f;
    for (int i = 0; i < 5; i++) v = clip_follow(v, 1.0f);
    CHECK(v > 0.95f && clip_follow(v, 0.0f) > 0.7f);
    printf(bad ? "%d failed\n" : "clip ok\n", bad);
    return bad != 0;
}
