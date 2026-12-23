/*
 * radio_vis: the web radio's visualizers, full screen pictures that move with the music. The ideas are dcplaya's: tunnel, city, halo, pulse, ridges,
 * galaxy and helix and the flat ones from enfilade's version, the landscape (fftvlr), the pipe (hyperpipe), the turning objects (lpo) and
 * the flight (fime) from Benjamin Gerard's and Vincent Penne's. Written new for this menu: dcplaya's draw through its own library.
 * Portable C (no KOS): sound in, triangles out.
 */
#pragma once

#include <stdint.h>

#include <bios_scene.h>

#define RV_SAMPLES 1024 /* sound looked at for a frame, mono */
#define RV_TEXLIST 0x2F00 /* the wall tile's picture: gfx_decal_override(RV_TEXLIST, picture) */
#define RV_TILE 64

int rv_count(void);
const char* rv_name(int which);
void rv_start(int which);
/* Once per frame: what is heard now (`hz` 0: nothing), `dt` seconds since the last one. */
void rv_step(const int16_t pcm[RV_SAMPLES], int hz, float dt);
/* `depth` 1: 1/w between 0.0001 and 0.14, in front of the BIOS's background; less puts all of it farther away. `alpha` 1: as it is. */
void rv_draw(const bscene_sink* sink, float depth, float alpha);
/* A tile with bright edges, for the walls (ARGB4444, RV_TILE square); four looks, rv_tile() is the one to show now (it changes on beats). */
void rv_make_tile(uint16_t* px, int look);
int rv_tile(void);
#define RV_TILES 4
