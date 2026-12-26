/*
 * accessory: A on a rumble pack in the File screen shakes it; A held on a microphone records, let go it is played back. bios_filescr.c draws them
 * (bfs_set_slot_fx). Everything is asked of the devices without waiting: the menu goes on.
 */
#pragma once

#include "bios_filescr.h"

void acc_pick(int slot, int microphone, int from_keyboard); /* A was pressed on it */
void acc_tick(bfs* fs, int shown);                          /* once a frame, on every screen; shown: the File screen is the one that is up */
void acc_end(void);                                         /* before another program starts */
