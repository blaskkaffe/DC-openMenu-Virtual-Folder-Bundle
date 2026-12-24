/*
 * vmu_art: the animated VMU LCD art for the menu.
 *
 * While no save owns the LCD, this owns it (and shows the player counts of the
 * Dreamcast Now! VMU setting as cards in between) and animates:
 *   - a gently spinning dithered render of the main menu's icon the cursor is
 *     on, or of the menu that is open (vmu_icon() in ui_bios.c says which), or
 *   - the swirl when there is no picture of that model.
 *
 * Frames are baked 48x32 1bpp bitmaps (tools/vmu-icons/gen_vmu_icons.py) in the
 * console's native LCD packing. Updating the LCD does not touch VMU flash; it
 * is a display-only effect that clears on its own when the VMU is unplugged.
 */
#pragma once

/* Reset state. Safe to call once at start-up (optional: state is zero-init). */
void vmu_art_init(void);

/* Choose what the idle art shows. Call one of these every frame before
 * vmu_art_tick() (which runs inside online_tick):
 *   vmu_art_set_waves()      - the swirl (the default / idle).
 *   vmu_art_set_model(model) - the spin loop for BIOS model `model`; falls back
 *                              to the swirl if that model has no baked icon. */
void vmu_art_set_waves(void);
void vmu_art_set_model(int model);

/* Once per frame from online_tick(), after dcnow_vmu_tick(). Advances the
 * animation and pushes a frame when it is this module's turn to own the LCD. */
void vmu_art_tick(void);

/* Force the next tick to repaint every VMU (e.g. one was just plugged in). */
void vmu_art_redraw(void);

/* Hand the LCD back before a game launches, so the library can leave the plain
 * icon on it. */
void vmu_art_release(void);
