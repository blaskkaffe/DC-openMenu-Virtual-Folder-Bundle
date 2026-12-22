/*
 * File: launch.h
 * Mount a GDEMU disc image and hand control to the game.
 */
#pragma once

#include <backend/gd_item.h>

/* Mount the image for `disc` and start it. Only returns if the launch failed. */
void launch_disc(const gd_item* disc);

/* PlayStation discs (type psx) start in Bleem! (BLEEM.BIN), or in Bloom (BLOOM.BIN) when it is on the menu disc and
 * chosen; the choice lasts until the menu is left. */
int launch_bloom_available(void);
void launch_set_psx_emulator(int bloom);
int launch_psx_emulator(void);

/* CodeBreaker cheats: PELICAN.BIN is on the menu disc; start a game with it (codes from CHEATS/<serial>.BIN, else
 * CHEATS/FCDCHEATS.BIN). Only returns if the launch failed. */
int launch_cheats_available(void);
void launch_cheats(const gd_item* disc);

/* To the BIOS menu: with the game's image in the drive (`mount`), its ID sent to a VM2 or the like (`send_id`), or just out (disc NULL). */
void launch_exit_to_bios(const gd_item* disc, int mount, int send_id);

/* How many memory cards take game IDs (VM2, VMU Pro, USB4Maple, Pico2Maple). Asks every card over the bus: not every frame. */
int launch_vm2_count(void);
/* At start: tell them the menu runs. Takes a second or more when there is one, nothing when there is none. */
void launch_vm2_menu_id(void);
