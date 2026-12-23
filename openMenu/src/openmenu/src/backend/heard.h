/*
 * heard: what comes out of the speakers now, in mono, for the visualizers. Whoever fills the sound RAM ring (radio.c, bgm.c: one plays at a
 * time) puts the same samples here and says where in them the chip is.
 */
#pragma once

#include <stdint.h>

#define HEARD 32768 /* samples kept */

int heard_open(void); /* memory for it (kept from then on): 1 or 0 */
void heard_put(uint32_t at, const int16_t* pcm, int n, int stereo); /* n samples (pairs when stereo), the first is number `at` */
/* The sound started at t0 (timer_us_gettime64()), the chip is `drift` samples ahead of the clock, `written` samples are put. t0 0: silence. */
void heard_note(uint64_t t0, int64_t drift, int64_t written, uint32_t rate);
/* The next n samples from where the chip is. Returns the sample rate, or 0 and silence when nothing plays. */
int heard_now(int16_t* out, int n);
