/*
 * ui_radio: the Web radio screen, behind the main menu's Music icon (the CD player when Settings > Music button says so). The BIOS's CD player: the disc turns, TRACK
 * is the station's number in its genre and TIME how long it has played; Previous, Stop, Play and Next do what they say, the fifth button
 * opens the station list (genres, then stations). the dial at the top tunes (Up goes to it, Left/Right turn it; its first stop is the audio CD). A does what is selected, Y stars the
 * station, X has the rest (visualizer full screen, volume, ...), START goes to the Internet, B back. The radio plays on when the screen is left, until a game starts.
 */
#pragma once

#include <bios_menu.h>

#include "input.h"

enum { URD_STAY, URD_LEAVE, URD_INTERNET, URD_CD, URD_SAVER };

void urd_open(bmenu* m, int pal);
int urd_handle(button_t b); /* URD_* */
void urd_sync(void);        /* once per frame, before drawing */
void urd_draw(void);
int urd_full_screen(void); /* a visualizer is on: the ground behind it is black and the menu's background is not drawn */
void urd_hover(float x, float y); /* the mouse, in screen pixels */
