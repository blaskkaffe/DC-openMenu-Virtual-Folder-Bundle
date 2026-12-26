/*
 * aica_pair: the sound chip's last two channels (62, 63), programmed from here and playing a ring in sound RAM, left and right. The BIOS's own
 * sound driver runs for the menu's sounds and the chip has room for one driver, so background music (bgm.c) and the web radio (radio.c)
 * play without one. One user at a time.
 */
#pragma once

#include <stdint.h>

#define AICA_RAM_END 0x200000u

enum { AICA_PCM16 = 0, AICA_ADPCM = 3 }; /* the chip's format numbers */

typedef struct aica_pair {
    int format;
    uint32_t base;     /* sound RAM of the left channel, the right one's follows */
    uint32_t ch_bytes; /* of one channel */
    uint32_t samples;  /* in it: a power of two, at most 65536 */
    uint32_t rate;     /* Hz */
    int stereo;        /* 0: only the left channel's ring, in the middle */
} aica_pair;

void aica_pair_start(const aica_pair* p); /* both on the same sample, from the start of the ring */
void aica_pair_stop(void);
/* Where the chip plays, in samples of the ring. `clock_pos` is where the clock says it should be: the register is shared with the BIOS's
 * driver, so the answer is only taken when it is near that. */
uint32_t aica_pair_position(const aica_pair* p, uint32_t clock_pos);
/* 0 loudest .. 255 silent (0.4 dB a step). Also for what is started later. */
void aica_pair_attenuate(int level);
/* Silent without forgetting how loud: while a microphone records and plays (accessory.c). */
void aica_pair_mute(int on);

/* A short recording, 16 bit, once, in the middle, on the channel before the pair (61). At most 65535 samples; `addr` in sound RAM. It has to be
 * stopped also when it has ended: a channel left on starts again with the next sound of the menu. */
void aica_clip_play(uint32_t addr, uint32_t samples, uint32_t rate);
void aica_clip_stop(void);
