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
static int next = -1;     /* the one that comes when the running one has faded away */
static float there = 1;   /* the running one's fade */
static float black;       /* full screen: the ground is black (1) or the BIOS's (0, those on the water) */
static float age, quiet = PATIENCE, shown; /* shown: 0 the waves, 1 the visualizer */
static uint64_t last_us;

/* The controllers and memory cards around the blob are models of the BIOS: drawn by the menu's own scene code into here, then as often as they are wanted. */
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
} poses[4];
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
    } m[] = {{17, 39.0f}, {1, 57.0f}}; /* the File screen's controller, the main menu's memory card */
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
                t[j].invw = (0.75f + 0.25f * v[j].invw) * invw; /* flatter than it is: nothing of it reaches into the blob */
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
vs_plugged(int pads, int cards) {
    rv_around(np_around() ? pads : 0, np_around() ? cards : 0);
    rv_rings(np_rings());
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
    if (next >= 0) { /* one goes, then the other comes */
        there -= dt * (1.0f / 0.5f);
        if (there <= 0) {
            there = 0;
            which = next;
            next = -1;
            rv_start(which);
        }
    } else if (there < 1) {
        there += dt * (1.0f / 0.7f);
        there = there > 1 ? 1 : there;
    }
    {
        rv_water w;
        rv_over_water(&w);
        const float to = w.over <= 0 && w.sea <= 0 && w.sky <= 0 ? 1.0f : 0;
        black += (to - black) * (dt * 4.0f > 1 ? 1 : dt * 4.0f);
    }
    age += dt;
    if (by_itself && hz && age > EVERY) {
        vs_choose(vs_which() + 1);
    }
    rv_step(pcm, hz, dt);
}

int
vs_background(void) {
    return loaded && shown > 0;
}

/* The BIOS's background as it is, or thinner, or seen by a camera that goes up and over its water. The corners come with their 1/w, so they
 * are put back into the space they are from (4000 pixels of lens; the water's middle at 0, -12.5, -390.6, its plane 78.75 degrees from facing the
 * eye), turned around the water's middle and seen again. */
#define LENS 4000.0f
#define SEA_Y -12.5f
#define SEA_Z -390.625f
#define SEA_TILT 1.37445f
static struct {
    float sky, sea; /* how much of each */
    float over, c, s;
    float in; /* the water drawn in: its size */
    const bscene_sink* out;
} look;

/* 0 when it is out of sight */
static int
look_at(const bscene_vtx* v, bscene_vtx* t, int n) {
    const float part = v[0].y < 240.0f ? look.sky : look.sea; /* the clouds are in the upper half, the water in the lower one */
    const uint32_t k = (uint32_t)(part * 256.0f);
    if (!k) {
        return 0;
    }
    for (int i = 0; i < n; i++) {
        t[i] = v[i];
        t[i].argb = (v[i].argb & 0x00FFFFFFu) | ((v[i].argb >> 24) * k >> 8) << 24;
        if (look.over > 0 || (look.in < 1 && v[0].y >= 240.0f)) {
            const float in = v[0].y < 240.0f ? 1.0f : look.in;
            const float w = 1.0f / v[i].invw, x = (v[i].x - 320.0f) * w * in, y = ((240.0f - v[i].y) * w * (1.0f / LENS) - SEA_Y) * in, z = (-w - SEA_Z) * in;
            const float y1 = y * look.c - z * look.s + SEA_Y * (1.0f - look.over), z1 = y * look.s + z * look.c + SEA_Z;
            t[i].invw = -1.0f / z1;
            t[i].x = 320.0f + x * t[i].invw;
            t[i].y = 240.0f - y1 * LENS * t[i].invw;
        }
    }
    return 1;
}
static void
look_triangle(void* user, const bscene_vtx v[3], bscene_texref tex) {
    bscene_vtx t[3];
    (void)user;
    if (look_at(v, t, 3)) {
        look.out->triangle(look.out->user, t, tex);
    }
}
static void
look_strip(void* user, const bscene_vtx* v, int n, bscene_texref tex) {
    bscene_vtx t[64];
    (void)user;
    while (n >= 3) { /* a long one in parts that share two corners */
        const int m = n < 64 ? n : 64;
        if (look_at(v, t, m)) {
            look.out->strip(look.out->user, t, m, tex);
        }
        v += m - 2;
        n -= m - 2;
    }
}

/* What the visualizer wants, as far as it is there (`shown`) */
static void
wanted(int full, rv_water* w) {
    *w = (rv_water){0, 1, 1, 0};
    if (loaded && (full || shown > 0)) {
        const float k = (full ? 1.0f : shown) * there;
        rv_over_water(w);
        w->over *= k;
        w->gather *= k;
        w->sky = 1.0f - k * (1.0f - w->sky);
        w->sea = 1.0f - k * (1.0f - w->sea);
        if (full) { /* no waves on the black */
            w->sky *= 1.0f - black, w->sea *= 1.0f - black;
        }
    }
}

void
vs_draw_waves(const dcbg_state* bg, int full, const bscene_sink* sink) {
    rv_water w;
    wanted(full, &w);
    if (w.over <= 0 && w.gather <= 0 && w.sky > 0.996f && w.sea > 0.996f) {
        bscene_draw_background(bg, sink);
    } else if (w.sky > 0.004f || w.sea > 0.004f) {
        bscene_sink s = *sink;
        look.out = sink;
        look.sky = w.sky, look.sea = w.sea, look.over = w.over;
        look.in = 1.0f - 0.45f * w.gather;
        look.c = cosf(w.over * SEA_TILT), look.s = sinf(w.over * SEA_TILT);
        s.triangle = look_triangle;
        s.strip = sink->strip ? look_strip : NULL;
        bscene_draw_background(bg, &s);
    }
}

static uint32_t
between(uint32_t a, uint32_t b, float k) {
    uint32_t o = 0xFF000000u;
    for (int sh = 0; sh <= 16; sh += 8) {
        const float x = (float)((a >> sh) & 255), y = (float)((b >> sh) & 255);
        o |= (uint32_t)(x + (y - x) * k) << sh;
    }
    return o;
}

void
vs_ground(int full, uint32_t* top, uint32_t* bottom) {
    rv_water w;
    wanted(full, &w);
    rv_water_colours(*bottom, bscene_background_tint());
    *top = between(*top, *bottom, w.over); /* from above there is no sky */
    if (full) {
        *top = between(*top, 0xFF000000u, black);
        *bottom = between(*bottom, 0xFF000000u, black);
    }
}

void
vs_draw(int full, const bscene_sink* sink) {
    if (loaded) {
        rv_water w;
        rv_over_water(&w);
        rv_draw(sink, full ? 1.0f : BACK_DEPTH, (full ? 1.0f : (BACK_ALPHA + (1.0f - BACK_ALPHA) * w.sea) * shown) * there);
    }
}

int
vs_which(void) {
    if (!loaded) { /* asked before any music: the saved one, not the first of the list (which would then be saved) */
        load();
    }
    return next >= 0 ? next : which;
}

void
vs_choose(int w) {
    if (!loaded) {
        load();
    }
    next = (w + rv_count()) % rv_count();
    next = next == which ? -1 : next;
    age = 0;
}

int
vs_auto(void) {
    if (!loaded) {
        load();
    }
    return by_itself;
}

void
vs_set_auto(int on) {
    by_itself = on != 0;
    age = 0;
}

void
vs_save(void) {
    np_set_visualizer(vs_which() | (by_itself ? AUTO : 0));
}

int
vs_music(void) {
    return loaded && shown > 0.5f;
}

int
vs_lights(const float balls[6][3], const bscene_sink* sink) {
    if (!loaded || shown <= 0) {
        return 0;
    }
    rv_lights(sink, balls, shown, 1.0f);
    return 1;
}
