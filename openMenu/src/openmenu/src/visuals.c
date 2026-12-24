/* visuals: see visuals.h. */
#include <math.h>
#include <string.h>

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

/* The falling things are models of the BIOS: drawn by the menu's own scene code into here, then as often as they are wanted. */
#define POSE_VTX 400
#define POSE_STRIPS 90
static struct pose {
    bscene_vtx v[POSE_VTX]; /* from the middle of the thing; invw as a part of its middle's */
    struct {
        short n;
        bscene_texref tex;
    } s[POSE_STRIPS];
    int nv, ns;
    float half; /* pixels */
} poses[6];
static struct pose* taking;
static bscene* things_scene;

static void
take_strip(void* user, const bscene_vtx* v, int n, bscene_texref tex) {
    struct pose* p = taking;
    (void)user;
    if (p->nv + n > POSE_VTX || p->ns >= POSE_STRIPS) {
        return;
    }
    memcpy(&p->v[p->nv], v, sizeof(*v) * (size_t)n);
    p->nv += n;
    p->s[p->ns].n = (short)n;
    p->s[p->ns++].tex = tex;
}
static void
take_triangle(void* user, const bscene_vtx v[3], bscene_texref tex) {
    take_strip(user, v, 3, tex);
}

static void
pose_thing(int slot, int kind, const float rot[3]) {
    static const struct {
        int model;
        float half; /* pixels at scale 1 */
    } m[] = {{17, 39.0f}, {1, 57.0f}, {61, 167.0f}}; /* the File screen's controller, the main menu's memory card, the CD player's disc */
    const bscene_sink s = {.triangle = take_triangle, .strip = take_strip};
    struct pose* p = taking = &poses[slot];
    p->nv = p->ns = 0;
    p->half = m[kind].half;
    bscene_draw_model(things_scene, m[kind].model, 320, 240, 1, rot, &s);
    float x = 320.0f, y = 240.0f;
    if (kind == RV_CARD) { /* this model does not lie around its own middle */
        float x0 = 1e6f, x1 = -1e6f, y0 = 1e6f, y1 = -1e6f;
        for (int i = 0; i < p->nv; i++) {
            x0 = p->v[i].x < x0 ? p->v[i].x : x0, x1 = p->v[i].x > x1 ? p->v[i].x : x1;
            y0 = p->v[i].y < y0 ? p->v[i].y : y0, y1 = p->v[i].y > y1 ? p->v[i].y : y1;
        }
        x = (x0 + x1) * 0.5f, y = (y0 + y1) * 0.5f;
    }
    for (int i = 0; i < p->nv; i++) {
        p->v[i].x -= x, p->v[i].y -= y;
        p->v[i].invw *= -BSCENE_PANEL_Z;
    }
}

static void
draw_thing(int slot, float x, float y, float half, float roll, float invw, float alpha, const bscene_sink* sink) {
    const struct pose* p = &poses[slot];
    const float k = half / p->half, c = cosf(roll) * k, s = sinf(roll) * k;
    const uint32_t a256 = (uint32_t)(alpha * 256.0f);
    const bscene_vtx* v = p->v;
    bscene_vtx t[64];
    for (int i = 0; i < p->ns; i++) {
        int n = p->s[i].n;
        while (n >= 3) {
            const int m = n < 64 ? n : 64;
            for (int j = 0; j < m; j++) {
                t[j].x = x + v[j].x * c - v[j].y * s;
                t[j].y = y + v[j].x * s + v[j].y * c;
                t[j].invw = v[j].invw * invw;
                t[j].u = v[j].u, t[j].v = v[j].v;
                t[j].argb = (v[j].argb & 0x00FFFFFFu) | ((v[j].argb >> 24) * a256 >> 8) << 24;
                t[j].oargb = v[j].oargb;
            }
            if (sink->strip) {
                sink->strip(sink->user, t, m, p->s[i].tex);
            } else {
                for (int j = 0; j + 2 < m; j++) {
                    sink->triangle(sink->user, t + j, p->s[i].tex);
                }
            }
            v += m - 2;
            n -= m - 2;
        }
        v += 2;
    }
}

void
vs_set_scene(bscene* scene) {
    static const rv_things things = {pose_thing, draw_thing};
    things_scene = scene;
    rv_set_things(scene ? &things : NULL);
}

static void
load(void) {
    gfx_decal_override(RV_TEXLIST, gfx_wave_picture());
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
}

int
vs_background(void) {
    return loaded && shown > 0;
}

/* The waves as they are, or thinner: every corner's alpha times `waves`. */
static float waves;
static const bscene_sink* waves_out;
static uint32_t
thin(uint32_t c) {
    return (c & 0x00FFFFFFu) | (uint32_t)((float)(c >> 24) * waves) << 24;
}
static void
waves_triangle(void* user, const bscene_vtx v[3], bscene_texref tex) {
    bscene_vtx t[3] = {v[0], v[1], v[2]};
    (void)user;
    for (int i = 0; i < 3; i++) {
        t[i].argb = thin(t[i].argb);
    }
    waves_out->triangle(waves_out->user, t, tex);
}
static void
waves_strip(void* user, const bscene_vtx* v, int n, bscene_texref tex) {
    static bscene_vtx t[256];
    (void)user;
    while (n >= 3) { /* a long one in parts that share two corners: an even number each, so that the triangles stay the same */
        const int m = n < 256 ? n : 256;
        for (int i = 0; i < m; i++) {
            t[i] = v[i];
            t[i].argb = thin(t[i].argb);
        }
        waves_out->strip(waves_out->user, t, m, tex);
        v += m - 2;
        n -= m - 2;
    }
}

float
vs_draw_waves(const dcbg_state* bg, int full, const bscene_sink* sink) {
    const float mine = loaded ? rv_waves() : 1.0f;
    waves = full ? mine : loaded ? 1.0f - shown * (1.0f - mine) : 1.0f;
    if (waves > 0.996f) {
        bscene_draw_background(bg, sink);
    } else if (waves > 0.004f) {
        bscene_sink s = *sink;
        waves_out = sink;
        s.triangle = waves_triangle;
        s.strip = sink->strip ? waves_strip : NULL;
        bscene_draw_background(bg, &s);
    }
    return waves;
}

uint32_t
vs_ground(uint32_t argb) {
    const float w = loaded ? rv_waves() : 1.0f;
    uint32_t o = 0xFF000000u;
    for (int sh = 0; sh <= 16; sh += 8) {
        o |= (uint32_t)((float)((argb >> sh) & 255) * w) << sh;
    }
    return o;
}

void
vs_draw(int full, const bscene_sink* sink) {
    if (loaded) {
        rv_draw(sink, full ? 1.0f : BACK_DEPTH, full ? 1.0f : (BACK_ALPHA + (1.0f - BACK_ALPHA) * rv_waves()) * shown);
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
