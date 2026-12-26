/*
 * File: dcnow_vmu.h
 * Project: openmenu
 * Dreamcast Now! on the VMU LCD: the player counts.
 */

#pragma once

#include <stdbool.h>

/* Once per frame from the main loop. Cheap unless something changed. */
void dcnow_vmu_tick(void);

/* True while the VMU is to show the player counts (the setting is on, the link up and a list read): vmu_art.c's cards. */
bool dcnow_vmu_screen_active(void);

/* Live player stats for the carousel's online cards. */
int dcnow_vmu_online_total(void);   /* total players online */
int dcnow_vmu_game_count(void);     /* games with at least one player */
/* The i-th busiest game: writes its code into `code` (<= cap) and returns its
 * player count, or -1 if there is no such game. */
int dcnow_vmu_game(int i, char* code, int cap);

/* Before a launch: no more counts. */
void dcnow_vmu_release(void);
