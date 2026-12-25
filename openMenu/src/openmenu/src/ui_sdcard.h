/*
 * ui_sdcard: what is on the serial SD card (an SD adapter or a DC-PicoLink / Project Atlantis cable), as a popup over the File screen's card
 * grid (Y there): its folders, the images of memory cards and the saves. A card's image and the saves of a folder open in the file browser
 * like a memory card (ui_files.h uif_open_sd), where they are copied and deleted. Other files are only shown.
 */
#pragma once

#include <bios_scene.h>

#include "input.h"

int usd_open(void);   /* 0, or -1 when there is no SD card. Starts where it was left. */
void usd_close(void);
int usd_is_open(void);
/* One button. What it wants: a sound (BAUDIO_SFX_*) or -1. */
int usd_handle(button_t b);
/* Once a frame: closes the list when what was picked is open in the file browser. -1 when it could not be read (once), else 0. */
int usd_step(void);
/* For the mouse: how many rows there are (0 while it reads) and the row the cursor is on. */
int usd_rows(void);
int* usd_row(void);
void usd_draw(bscene* s);
