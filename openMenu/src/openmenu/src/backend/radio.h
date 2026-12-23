/*
 * radio: plays an internet radio station (MP3 over http) while the menu runs. The way it works comes from dcplaya's radio: an HTTP stream into
 * a buffer, a decoder that takes from it, the station's own name and the song from the "icy" lines. dcplaya itself is built on a KOS 1.3 of
 * its own, with its own sound firmware and network code; here the network is this menu's (dcnow_net.c), the decoder is minimp3 (about a
 * tenth of the CPU for 128 kbit/s) and the sound goes out through aica_pair.
 * Two threads below the menu's priority: one receives, one decodes and fills the sound RAM.
 */
#pragma once

#include <stdint.h>

#include "radio_list.h"

enum { RADIO_OFF, RADIO_WAITING /* for the console to be online */, RADIO_CONNECTING, RADIO_BUFFERING, RADIO_PLAYING, RADIO_FAILED };

typedef struct radio_status {
    int state;
    char station[RL_NAME]; /* the name in the list, or the station's own when that has none */
    char title[128];       /* the song, "" when the station does not say */
    char note[64];         /* RADIO_FAILED: why */
    int kbps, hz, channels;
    int seconds;           /* of sound played since the station was chosen */
    int buffered;          /* percent of what is waited for (RADIO_BUFFERING) */
} radio_status_t;

/* Main thread. */
void radio_play(const rl_station* s);
void radio_stop(void);
void radio_tick(int online); /* once per frame, after bgm_tick() */
void radio_status(radio_status_t* out);
void radio_set_volume(int percent); /* 0..100 */
int radio_volume(void);
void radio_shutdown(void); /* before another program starts and before the connection is taken down: threads and sockets are gone after it */

/* What comes out of the speakers now, `n` samples of it mixed to mono (for the visualizers). Returns the sample rate, or 0 and silence when
 * nothing plays. n at most 2048. */
int radio_heard(int16_t* out, int n);

int radio_has_sound(void); /* a station is chosen: the background music stays silent */
