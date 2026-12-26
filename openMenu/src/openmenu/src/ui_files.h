/*
 * ui_files: the File screen, the BIOS File screen for the memory cards: pick a card, browse its
 * files, copy files to another card, delete them, reset a card. The screen is bios_filescr; ui_bios.c calls in here.
 */
#pragma once

#include <bios_menu.h>

#include "input.h"

/* Show the screen (replaces the scene of `menu`). */
void uif_open(bmenu* menu);
void uif_set_pal(int pal); /* PAL console: the BACK arrow colour; call after uif_open() */

/* One button (taken by the screen on its next step). Returns 0. Besides the controller's buttons: Y (same game, as X), Page Up / Down
 * (a page of files, a page of icons). */
void uif_tick(int shown); /* once a frame on every screen; shown: this one is up, nothing over it */
int uif_handle(button_t b);
int uif_busy(void); /* a save is being copied or deleted */

/* The controller picked with A in the card grid's top row (1 + port), 0 if none since the last call. */
int uif_pad_picked(void);
/* The adapter on a port said what it is (when its screen was opened): the controller's pill shows it while it stays plugged. */
void uif_set_pad_adapter(int port, const char* name);

/* One 60 Hz step of the screen, after bmenu_update(). Returns 1 once the screen has been left. */
int uif_step(void);

/* Once per frame after the logic steps: one memory card access (reading a card, a file header, or a step of a
 * copy, deletion or memory reset). */
void uif_sync(void);

/* Everything of the screen (the caller has drawn the background). */
void uif_draw(void);

/* The mouse at (x, y) pixels on the 640x480 picture: the cursor goes to what is under it (a card, BACK, a file, a popup choice,
 * an icon, a colour, a button), as a direction key would. Returns 1 if the pointer is over such a thing, so a click on it
 * (BTN_A) can be told from a click on nothing, which does nothing. */
int uif_hover(float x, float y);

/* The memory card slot (0 A1 ... 7 D2) the cursor is on while the card grid waits for a choice, with a formatted card in it; -1 at any other
 * time. X there opens the Serial VMU menu. */
int uif_grid_slot(void);
/* The card grid waits for a choice, whatever the cursor is on. */
int uif_grid_idle(void);
/* Opens a card's image (image 1) or a folder with saves of the SD card in the file browser; its files are read first. */
void uif_open_sd(const char* path, int image);
int uif_sd_state(void); /* 1 being read, 0 open (or nothing asked for), -1 it could not be read (said once) */
int uif_sd_left(void);  /* 1 once after it was left with B */
/* The card in `slot` changed behind the screen's back (a Serial VMU save copied onto it): read it again. */
void uif_reload_card(int slot);

/* 1 while the screen has pages the mouse wheel should turn (the file window, the icon picker) instead of moving the cursor. */
int uif_pages(void);
