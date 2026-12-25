/*
 * ui_radio: the music screen, behind the main menu's Music icon: the songs of the menu disc's MUSIC folder and, with the online features on, web radio. The
 * BIOS's CD player: the disc turns, the digits are the station's or song's number and how long it has played; Previous, Stop, Play and Next do what they say, the fifth button
 * opens the station list (genres, then stations). the dial at the top tunes (Up goes to it, Left/Right turn it). A does what is selected, Y stars the
 * station, X has the rest (visualizer full screen, volume, ...), START goes to the Internet, B back. The radio plays on when the screen is left, until a game starts.
 */
#pragma once

#include <bios_menu.h>

#include "input.h"

enum { URD_STAY, URD_LEAVE, URD_SAVER };

void urd_open(bmenu* m, int pal, int web_allowed);
void urd_tick(int online, int web_allowed); /* once per frame on every screen while something plays, after bgm_tick(): goes on to the next song */
int urd_handle(button_t b); /* URD_* */
void urd_sync(void);        /* once per frame, before drawing */
void urd_draw(void);
int urd_full_screen(void); /* a visualizer is on: the ground behind it is black and the menu's background is not drawn */
void urd_hover(float x, float y); /* the mouse, in screen pixels */
