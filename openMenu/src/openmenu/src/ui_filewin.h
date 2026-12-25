/*
 * ui_filewin: the File screen's windows (copy, delete, which card, replace, the card's own menu) in the look of the other popups
 * (ui_popup.h). What they ask and what the answers do is bios_filescr's (bfs_window_get); this only draws them and tells it where the rows
 * are, for the mouse.
 */
#pragma once

#include <bios_filescr.h>

void ufw_open(void); /* the File screen opens: nothing is kept from before */
void ufw_draw(bfs* fs, bscene* s);
