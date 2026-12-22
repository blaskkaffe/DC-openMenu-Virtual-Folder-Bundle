/*
 * bgm: background music from /cd/BGM.ADP (openMenu 1.7.x: Yamaha ADPCM with a 32 byte "OMBG" header, made by the Card Manager), looped,
 * while Settings > Play BGM is on. openMenu plays it with KOS's sound driver; this menu runs the BIOS's own driver for its sounds, and the
 * sound chip has room for one. So the music does not go through a driver: two of the chip's 64 channels (the last two) are programmed from
 * here and play a ring in the sound RAM above the BIOS's banks. A thread reads the file and keeps the ring full.
 */
#pragma once

void bgm_init(void);     /* once, after sound_init(): looks for the file */
int bgm_available(void); /* there is a track (the setting is only shown then) */
void bgm_tick(void);     /* once per frame: follows the setting */
void bgm_shutdown(void); /* before the disc changes or another program starts: silent, file closed */
