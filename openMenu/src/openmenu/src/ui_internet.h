/* ui_internet: the Internet screen. It is a sheet behind the main menu's grey bar: START (or the Internet icon) lets the bar slide down to the
 * bottom of the screen and the sheet comes with it (ui_bios.c moves it), START or B pushes it up again. Tabs at the top pick the page
 * (Online, Play, Events, Chat, Settings; Left/Right), X switches between the two lists of a page, A acts, Y stars. */
#pragma once

#include <bios_menu.h>

#include "input.h"

#define UIN_SHEET_H 418.0f /* pixels of the sheet above the bar */

/* `m`: a menu of its own for this screen's objects (all others in it are removed) */
void uin_open(bmenu* m);
/* Whether META.DAT is loaded (which games have online play comes from it). */
void uin_set_meta(int loaded);
/* How a game of the card is started from here (the game list's start, which restores the Serial VMU first and returns 1 when it
 * took over). Without it games are launched directly. */
struct gd_item;
void uin_set_launch(int (*start)(const struct gd_item*));
/* A button. Returns 1 when the sheet is to go up. */
int uin_handle(button_t b);
/* Once per frame, before drawing: connection, lists, objects. */
void uin_sync(void);
void uin_draw(void);
/* a browser disc (Dreamkey, Planetweb, ...), by its title */
int uin_is_browser(const char* name);
/* The mouse over a row selects it (screen pixels). */
void uin_hover(float x, float y);
/* A left click at x, y (on the 640 px picture): the button to act on: the key of the popup button under it, START on the bar,
 * none on a tab (which opens), A anywhere else. */
button_t uin_click(float x, float y, button_t b);
