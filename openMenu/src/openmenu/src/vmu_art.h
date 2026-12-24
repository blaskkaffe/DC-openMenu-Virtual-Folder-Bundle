/*
 * vmu_art: the animated VMU LCD art for the menu.
 *
 * While no save owns the LCD, this owns it (and shows the player counts of the
 * Dreamcast Now! VMU setting as cards in between):
 * a gently wagging dithered picture of the main menu's icon the cursor is on, or
 * of the menu that is open (vmu_icon() in ui_bios.c says which).
 *
 * The pictures are drawn while the menu runs, from the models in the console's
 * own BIOS ROM (bios_lcd.c); none are stored in the program. Updating the LCD
 * does not touch VMU flash; it is a display-only effect that clears on its own
 * when the VMU is unplugged.
 */
#pragma once

#include <bios_rom.h>

/* Once at start-up: where the models are. */
void vmu_art_init(const bios_rom* rom);

/* The model to show (a ROM model, or a BMODEL_* of bios_models.h), every frame
 * before vmu_art_tick() (which runs inside online_tick). */
void vmu_art_set_model(int model);

/* Once per frame from online_tick(), after dcnow_vmu_tick(). Advances the
 * animation and pushes a frame when it is this module's turn to own the LCD. */
void vmu_art_tick(void);

/* Force the next tick to repaint every VMU (e.g. one was just plugged in). */
void vmu_art_redraw(void);

/* Hand the LCD back before a game launches, so the library can leave the plain
 * icon on it. */
void vmu_art_release(void);
