/*
 * clip: a short recording of a voice: made ready to be played (its rest level taken out, as loud as it can be, no click at the ends), and how
 * loud it is at a place, for the pictures. No hardware: test/clip_test.c.
 */
#pragma once

#include <stdint.h>

/* n samples in place. Returns 0 when there is nothing in them to hear (or fewer than a tenth of a second), else how many times louder they are now (at most 16). */
float clip_finish(int16_t* pcm, int n, int rate);
/* 0..1: the level of the samples that end at `at`, against `full` (the loudest one is 1). */
float clip_level(const int16_t* pcm, int n, int at, float full);
/* A picture follows a louder sound at once and a quieter one slowly. */
float clip_follow(float shown, float level);
