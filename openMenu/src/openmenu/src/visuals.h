/*
 * visuals: the visualizers (radio_vis.c) in the menu. While music plays (the web radio or the background music) the chosen one takes the place
 * of the waves behind every screen; ui_radio.c shows it full screen as well. The sound of an audio CD goes from the drive to the sound chip
 * without passing the CPU, so there the waves stay.
 */
#pragma once

#include <bios_scene.h>

void vs_set_scene(bscene* scene); /* the menu's: the controllers and memory cards around the blob are drawn with it */
void vs_plugged(int pads, int cards); /* what is plugged in, for those (rv_around); they show while np_around() is on */
void vs_tick(int full);   /* once per frame, before drawing; full: it is on the whole screen, music or not */
int vs_background(void);  /* a visualizer is behind the menu */
void vs_draw_waves(const dcbg_state* bg, int full, const bscene_sink* sink); /* the BIOS's background, as the visualizer wants it: thinner, or seen from above */
void vs_ground(int full, uint32_t* top, uint32_t* bottom); /* the ground's colours for it; black behind a full screen one without the water */
void vs_draw(int full, const bscene_sink* sink);

int vs_which(void);
void vs_choose(int which); /* goes round at both ends */
int vs_auto(void);         /* another one every 40 seconds */
void vs_set_auto(int on);
void vs_save(void);        /* both are kept with the Internet settings (netprefs.c) */

/* The screensaver's lights with music in them; 0 when none has played for a while: the BIOS's own are to be drawn. */
int vs_lights(const float balls[6][3], const bscene_sink* sink);
int vs_music(void); /* something is heard */
