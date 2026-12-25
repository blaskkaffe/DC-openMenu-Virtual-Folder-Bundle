/*
 * music_sd: the MP3s in the MUSIC folder of the serial SD card (an SD adapter or a DC-PicoLink / Project Atlantis cable), as lines like those
 * of the menu disc's MUSIC.LST (radio_list.h), with the whole path as the file. Its folders are the list's folders, one level deep. Artist
 * and title come from the file name ("03 - Artist - Title.mp3"): opening every file for its tag would take seconds over the serial port.
 * Portable C, host-tested (test/radio_test.c).
 */
#pragma once

#include <stddef.h>

#ifndef MSD_ROOT
#define MSD_ROOT "/sd/MUSIC"
#endif
#define MSD_MOST 600 /* songs */

/* `head` (may be NULL), then the songs under `root`; *len: its length. malloc'd; NULL when there is neither. */
char* msd_list(const char* root, const char* head, size_t* len);
