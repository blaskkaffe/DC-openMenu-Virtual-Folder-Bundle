/*
 * radio_vis: the web radio's visualizers, full screen pictures that move with the music. The ideas are dcplaya's: tunnel, city, halo, pulse, ridges
 * and helix and the flat ones from enfilade's version, the landscape (fftvlr), the pipe (hyperpipe), the turning objects (lpo) and
 * the flight (fime) from Benjamin Gerard's and Vincent Penne's; the ripples are this menu's own. Written new for this menu: dcplaya's draw through its own library.
 * Portable C (no KOS): sound in, triangles out.
 */
#pragma once

#include <stdint.h>

#include <bios_scene.h>

#define RV_SAMPLES 1024 /* sound looked at for a frame, mono */
#define RV_TEXLIST 0x2F00 /* the picture on everything: gfx_decal_override(RV_TEXLIST, gfx_wave_picture()) */

int rv_count(void);
const char* rv_name(int which);
int rv_is_blob(int which); /* one with the blob in the middle of the screen (the Water ones) */
void rv_start(int which);
/* What the running one wants of the BIOS's background behind it: how far the camera has gone over the water (0 as in the menu, 1 looking
 * straight down on it), and how much of the clouds and of the water there is. */
typedef struct {
    float over, sky, sea;
    float gather; /* the water drawn in to its middle: 0 as it is, 1 it has become the blob */
} rv_water;
void rv_over_water(rv_water* w);
/* The colour of the ground behind the BIOS's water and the tint of its waves: what flows in the water's own colours has them. */
void rv_water_colours(uint32_t ground, uint32_t tint);
/* Once per frame: what is heard now (`hz` 0: nothing), `dt` seconds since the last one. */
void rv_step(const int16_t pcm[RV_SAMPLES], int hz, float dt);
/* `depth` 1: 1/w between 0.0001 and 0.14, in front of the BIOS's background; less puts all of it farther away. `alpha` 1: as it is. */
void rv_draw(const bscene_sink* sink, float depth, float alpha);

/* What is plugged in, going round the blob (Water pulse, helix, objects, all of them): the BIOS's models of the controller and the memory card.
 * `pose` turns the model of `kind` by `rot` (degrees) and keeps it as number `slot` (0..3); `draw` puts that one on the screen: its middle at
 * x, y, `half` pixels from there to its side, rolled by `roll` (radians), at the depth `invw`. */
enum { RV_PAD, RV_CARD };
typedef struct {
    void (*pose)(int slot, int kind, const float rot[3]);
    void (*draw)(int slot, float x, float y, float half, float roll, float invw, float alpha, const bscene_sink* sink);
} rv_things;
void rv_set_things(const rv_things* things);
void rv_rings(int on); /* the rings the sound makes on the water (the Ripples and Water ones); 0: only the waves */
void rv_around(int pads, int cards); /* bits: ports A to D; sockets A1, A2, B1 ... D2; 0, 0: nothing */

/* The screensaver while music plays (after rv_step): the BIOS's lights, moved by the sound. `balls`: where the BIOS's six are, in pixels, the
 * third how far in front; `music` 0 only those ... 1 the music's. */
void rv_lights(const bscene_sink* sink, const float balls[6][3], float music, float invw);
