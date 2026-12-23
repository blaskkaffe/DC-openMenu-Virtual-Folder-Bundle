/* visuals: see visuals.h. */
#include <stdlib.h>

#include <arch/timer.h>

#include "backend/heard.h"
#include "gfx.h"
#include "netprefs.h"
#include "radio_vis.h"
#include "visuals.h"

#define AUTO 128 /* np_visualizer(): they change by themselves */
#define EVERY 40.0f
#define FADE 0.6f    /* seconds from the waves to the visualizer */
#define PATIENCE 3.0f /* a radio that loads again for a moment does not bring the waves back */
/* Behind a menu: all of it farther away than the menu's own objects (1/w from 0.0025; the nearest corner here is 0.14) and thinner. */
#define BACK_DEPTH 0.0155f
#define BACK_ALPHA 0.6f

static int which, by_itself, loaded;
static float age, quiet = PATIENCE, shown; /* shown: 0 the waves, 1 the visualizer */
static uint64_t last_us;
static int tiles[RV_TILES] = {-1, -1, -1, -1};

static void
load(void) {
    unsigned short* px = malloc(RV_TILE * RV_TILE * sizeof(*px));
    for (int i = 0; px && i < RV_TILES; i++) {
        rv_make_tile(px, i);
        tiles[i] = gfx_dyn_create(px, RV_TILE, RV_TILE);
    }
    free(px);
    by_itself = (np_visualizer() & AUTO) != 0;
    which = np_visualizer() & (AUTO - 1);
    which = which < rv_count() ? which : 0;
    rv_start(which);
    loaded = 1;
}

void
vs_tick(int full) {
    static int16_t pcm[RV_SAMPLES] __attribute__((aligned(32)));
    const uint64_t now = timer_us_gettime64();
    const float dt = (float)(unsigned)(now - last_us > 100000 ? 100000 : now - last_us) * 1e-6f;
    last_us = now;
    const int hz = heard_now(pcm, RV_SAMPLES);
    quiet = hz ? 0 : quiet + dt;
    const int want = quiet < PATIENCE;
    shown += want ? dt * (1.0f / FADE) : -dt * (1.0f / FADE);
    shown = shown < 0 ? 0 : shown > 1 ? 1 : shown;
    if (!full && !want && shown <= 0) {
        return;
    }
    if (!loaded) {
        load();
    }
    age += dt;
    if (by_itself && hz && age > EVERY) {
        vs_choose(which + 1);
    }
    rv_step(pcm, hz, dt);
    gfx_decal_override(RV_TEXLIST, tiles[rv_tile()]);
}

int
vs_background(void) {
    return !loaded || shown <= 0 ? 0 : shown < 1 ? 1 : 2;
}

void
vs_draw(int full, const bscene_sink* sink) {
    if (loaded) {
        rv_draw(sink, full ? 1.0f : BACK_DEPTH, full ? 1.0f : BACK_ALPHA * shown);
    }
}

int
vs_which(void) {
    return which;
}

void
vs_choose(int w) {
    if (!loaded) {
        load();
    }
    which = (w + rv_count()) % rv_count();
    rv_start(which);
    age = 0;
}

int
vs_auto(void) {
    return by_itself;
}

void
vs_set_auto(int on) {
    by_itself = on != 0;
    age = 0;
}

void
vs_save(void) {
    np_set_visualizer(which | (by_itself ? AUTO : 0));
}
