/*
 * visuals: the visualizers (radio_vis.c) in the menu. While music plays (the web radio or the background music) the chosen one takes the place
 * of the waves behind every screen; ui_radio.c shows it full screen as well. The sound of an audio CD goes from the drive to the sound chip
 * without passing the CPU, so there the waves stay.
 */
#pragma once

#include <bios_scene.h>

void vs_tick(int full);   /* once per frame, before drawing; full: it is on the whole screen, music or not */
int vs_background(void);  /* 0 the waves alone, 1 changing over (both are drawn), 2 the visualizer alone */
void vs_draw(int full, const bscene_sink* sink);

int vs_which(void);
void vs_choose(int which); /* goes round at both ends */
int vs_auto(void);         /* another one every 40 seconds */
void vs_set_auto(int on);
void vs_save(void);        /* both are kept with the Internet settings (netprefs.c) */
