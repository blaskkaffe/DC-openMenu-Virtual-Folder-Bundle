/*
 * radio_vis: the web radio's visualizers, full screen pictures that move with the music. The ideas are dcplaya's: tunnel, city, halo, pulse, ridges,
 * galaxy and helix and the flat ones from enfilade's version, the landscape (fftvlr), the pipe (hyperpipe), the turning objects (lpo) and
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
void rv_start(int which);
float rv_waves(void); /* how much of the BIOS's waves the running one wants behind it now: 0 none, 1 all */
/* Once per frame: what is heard now (`hz` 0: nothing), `dt` seconds since the last one. */
void rv_step(const int16_t pcm[RV_SAMPLES], int hz, float dt);
/* `depth` 1: 1/w between 0.0001 and 0.14, in front of the BIOS's background; less puts all of it farther away. `alpha` 1: as it is. */
void rv_draw(const bscene_sink* sink, float depth, float alpha);

/* The BIOS's own things for the falling ones. `pose` turns the model of `kind` by `rot` (degrees) and keeps it as number `slot` (0..5); `draw`
 * puts that one on the screen: its middle at x, y, `half` pixels from there to its side, rolled by `roll` (radians), at the depth `invw`. */
enum { RV_PAD, RV_CARD, RV_CD };
typedef struct {
    void (*pose)(int slot, int kind, const float rot[3]);
    void (*draw)(int slot, float x, float y, float half, float roll, float invw, float alpha, const bscene_sink* sink);
} rv_things;
void rv_set_things(const rv_things* things);
