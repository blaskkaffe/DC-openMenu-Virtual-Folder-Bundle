/*
 * bios_scene: BIOS menu state to screen-space triangles, see bios_scene.h.
 */
#include "bios_scene.h"
#include "bios_models.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define NEAR_Z (-1.0f) /* anything closer than this to the camera plane is dropped */
#define MAX_MESH_VERTS 4096 /* nj_model never produces more */

/* Lighting, as the BIOS sets it up (gui_main 0x8C0105D4): one directional light along the view axis,
 * njSetLightIntensity(light, spc 1.4, dif 0.3, amb 0), njSetAmbient(0.5, 0.5, 0.5). See bios_lit(). */
#define LIGHT_AMBIENT 0.5f
#define LIGHT_DIFFUSE 0.3f
#define LIGHT_SPECULAR 1.4f
#define STRIP_IGNORE_LIGHT 0x01
#define STRIP_IGNORE_SPECULAR 0x02
#define STRIP_IGNORE_AMBIENT 0x04
#define STRIP_DOUBLE_SIDED 0x10
#define STRIP_ENV 0x40 /* environment mapping: u, v come from the vertex normal, not from the file */

/* Per-object scratch for the vertices of the mesh being drawn (the engine is single threaded). One record a vertex, the size of a cache
 * line: as an array per value (4096 floats = 16 KB, the whole data cache of the SH-4, which is direct mapped) every value of a vertex fell
 * on the same line and threw the one before out: most of the scene's time was cache misses. */
typedef struct {
    float x, y, w; /* on the screen; w is 1/w */
    float d;       /* max(0, -(L.N)) (1 when the vertex has no normal) */
    /* the lit colours for the strip being drawn: a vertex is shared by up to three triangles of a strip (and by neighbouring strips of the
     * same material), so they are worked out once; valid while stamp is lit_now */
    uint32_t argb, oargb, stamp;
    uint32_t ok;   /* in front of the camera */
} scratch_vertex;
static scratch_vertex scratch[MAX_MESH_VERTS] __attribute__((aligned(32)));
static struct {
    float u, v;
} scratch_env[MAX_MESH_VERTS]; /* environment map u, v per vertex */
static uint32_t lit_now;

void
bscene_init(bscene* s, const bios_rom* rom) {
    bscene_cache_clear();
    memset(s, 0, sizeof(*s));
    s->rom = rom;
    s->parts = BSCENE_PART_ALL;
}

void
bscene_free(bscene* s) {
    for (int i = 0; i < BSCENE_MODEL_CACHE; i++) {
        if (s->model_state[i] == 1) {
            nj_object_free(&s->models[i]);
        }
    }
    for (int i = 0; i < BMODEL_COUNT; i++) {
        if (s->custom_state[i] == 1) {
            nj_object_free(&s->custom[i]);
        }
    }
    for (int i = 0; i < s->motion_count; i++) {
        if (s->motions[i].state == 1) {
            nj_motion_free(&s->motions[i].data);
        }
    }
    memset(s, 0, sizeof(*s));
}

static const nj_object*
get_model(bscene* s, int idx) {
    if (idx >= BMODEL_BASE && idx < BMODEL_END) {
        int c = idx - BMODEL_BASE;
        if (s->custom_state[c] == 0) {
            s->custom_state[c] = bmodel_build(idx, &s->custom[c]) == 0 ? 1 : 2;
            if (s->custom_state[c] == 1 && idx == BMODEL_PODIUM) {
                bmodel_podium_digits(s->rom, &s->custom[c]); /* without the ROM's digits it stays a bare stand */
            }
        }
        return s->custom_state[c] == 1 ? &s->custom[c] : NULL;
    }
    if (idx < 0 || idx >= BSCENE_MODEL_CACHE) {
        return NULL;
    }
    if (s->model_state[idx] == 0) {
        uint32_t addr = bios_model_addr(s->rom, idx);
        s->model_state[idx] = (addr && nj_object_load(s->rom, addr, &s->models[idx]) == 0) ? 1 : 2;
        if (idx == 0 && s->model_state[idx] == 1) {
            bmodel_fix_back(&s->models[idx]); /* the BACK marker with four identical corners */
        }
    }
    return s->model_state[idx] == 1 ? &s->models[idx] : NULL;
}

static const nj_motion*
get_motion(bscene* s, int model, int motion, int node_count) {
    for (int i = 0; i < s->motion_count; i++) {
        if (s->motions[i].model == model && s->motions[i].motion == motion) {
            return s->motions[i].state == 1 ? &s->motions[i].data : NULL;
        }
    }
    if (s->motion_count >= BSCENE_MOTION_CACHE) {
        /* full: start again (every screen uses only a few motions; what it needs is loaded again next) */
        for (int i = 0; i < s->motion_count; i++) {
            if (s->motions[i].state == 1) {
                nj_motion_free(&s->motions[i].data);
            }
        }
        s->motion_count = 0;
    }
    int n = s->motion_count++;
    s->motions[n].model = model;
    s->motions[n].motion = motion;
    uint32_t addr = bios_motion_addr(s->rom, motion);
    s->motions[n].state = (addr && nj_motion_load(s->rom, addr, node_count, &s->motions[n].data) == 0) ? 1 : 2;
    return s->motions[n].state == 1 ? &s->motions[n].data : NULL;
}

int
bscene_project(nj_vec3 p, float* sx, float* sy, float* invw) {
    if (p.z > NEAR_Z) {
        return 0;
    }
    float iw = 1.0f / -p.z;
    *sx = BSCENE_SCREEN_W / 2 + BSCENE_FOCAL * p.x * iw;
    *sy = BSCENE_SCREEN_H / 2 - BSCENE_FOCAL * p.y * iw;
    *invw = iw;
    return 1;
}


/* ---- object output cache --------------------------------------------------------------------------------
 * Most objects look the same from one frame to the next (the icons at rest, the panel, the BACK marker, rows
 * that do not move). Their triangles are kept, keyed by everything that goes into drawing them, and sent again
 * without transforming, lighting or projecting anything. When the pool is full everything is dropped and filled
 * again from what the next frames draw. */
#define CACHE_VERTS 12288 /* vertices of the kept strips */
#define CACHE_RUNS 2048   /* kept strips */
#define CACHE_ENTRIES 128
#define HEADER_MODEL 7 /* the header bar (BMENU_HEADER_MODEL) */

typedef struct {
    uint32_t flags;
    uint16_t model, motion, texlist, pad;
    float pos[3];
    int32_t rot[3];
    float scl[3];
    float color[4];
    float depth_mul;
    float mframe;
    int stretch_on;
    float stretch_a, stretch_b, stretch_f;
    float stretch_yc, stretch_yd, stretch_yx;
    int small_left;
    int no_decals, panel_on, fullbright;
    float panel_fx, panel_fy;
    int fit_kind;
    float fit_p[6];
    uint32_t panel_accent;
    uint32_t header_bar_argb;
    int ovr_n;
    struct { /* last: only the ones in use are written and compared (KEY_BYTES) */
        int node, poly;
        uint32_t argb;
        int lit;
    } ovr[BSCENE_OVR_MAX];
} draw_key;
#define KEY_BYTES(k) (offsetof(draw_key, ovr) + (size_t)(k)->ovr_n * sizeof((k)->ovr[0]))

typedef struct {
    int first, n; /* vertices in cache_vpool */
    bscene_texref tex;
} cached_run;

typedef struct {
    draw_key key;
    int first, count;
    int valid;
} cache_entry;

static bscene_vtx cache_vpool[CACHE_VERTS];
static int cache_vpool_n;
static cached_run cache_runs[CACHE_RUNS];
static int cache_runs_n;
static cache_entry cache_entries[CACHE_ENTRIES];
static uint32_t cache_hash[CACHE_ENTRIES]; /* the entries' hashes side by side: the search touches a few cache lines, not every entry */
static int cache_entry_n;
static int cache_disabled;

/* Drawing states seen before: only a state drawn in three frames in a row is kept. One that changes every frame would only fill
 * the pool, and so would a looping motion, whose states come back every few frames, or one that moves every other frame (the
 * globe turning at 30 steps a second): each time the pool is full it is emptied, and everything at rest is transformed again.
 * Keyed by the state's hash, so objects built on the fly (panels, rows) count too. */
#define SEEN_SLOTS 512
#define SEEN_RUN 3
static struct {
    uint32_t key;   /* hash | 1, 0 = free */
    uint32_t frame; /* the frame it was last drawn in */
    uint32_t run;   /* in how many frames in a row, up to then */
} seen[SEEN_SLOTS];
static int seen_n;
static uint32_t draw_frame;

void
bscene_cache_next_frame(void) {
    draw_frame++;
}

static int
seen_before(uint32_t hash) {
    uint32_t key = hash | 1u, i = (hash >> 1) & (SEEN_SLOTS - 1);
    for (;;) {
        if (seen[i].key == key) {
            if (draw_frame == seen[i].frame + 1u) {
                seen[i].run = seen[i].run < SEEN_RUN ? seen[i].run + 1u : SEEN_RUN;
            } else if (draw_frame != seen[i].frame) {
                seen[i].run = 1; /* not in the frame before: start counting again */
            }
            seen[i].frame = draw_frame;
            return seen[i].run >= SEEN_RUN;
        }
        if (!seen[i].key) {
            break;
        }
        i = (i + 1) & (SEEN_SLOTS - 1);
    }
    if (seen_n >= SEEN_SLOTS * 3 / 4) { /* fairly full: start over */
        memset(seen, 0, sizeof(seen));
        seen_n = 0;
        i = (hash >> 1) & (SEEN_SLOTS - 1);
    }
    seen[i].key = key;
    seen[i].frame = draw_frame;
    seen[i].run = 1;
    seen_n++;
    return 0;
}

/* capture state while an object is drawn for the first time */
static const bscene_sink* cap_out;
static int cap_first_run, cap_first_vtx, cap_overflow;

static void
cache_flush(void) {
    cache_vpool_n = 0;
    cache_runs_n = 0;
    cache_entry_n = 0;
}

static void
seen_clear(void) {
    memset(seen, 0, sizeof(seen));
    seen_n = 0;
}

void
bscene_cache_clear(void) {
    cache_flush();
    seen_clear();
}

void
bscene_cache_enable(int on) {
    cache_disabled = !on;
    bscene_cache_clear();
}

static uint32_t
key_hash(const draw_key* k) {
    const uint32_t* w = (const uint32_t*)k;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < KEY_BYTES(k) / 4; i++) {
        h = (h ^ w[i]) * 16777619u;
    }
    return h;
}

static void
make_key(const bscene* s, const bvm_obj* o, const float scl[3], const float* offs, draw_key* k) {
    memset(k, 0, offsetof(draw_key, ovr));
    k->flags = o->flags;
    k->model = o->model;
    k->motion = (o->flags & BVM_F_MOTION) ? o->motion : 0;
    k->texlist = o->texlist;
    memcpy(k->pos, o->pos, sizeof(k->pos));
    k->pos[0] += o->model_off[0];
    k->pos[1] += o->model_off[1];
    k->pos[2] += o->model_off[2];
    memcpy(k->rot, o->rot, sizeof(k->rot));
    memcpy(k->scl, scl, sizeof(k->scl));
    if (offs) {
        memcpy(k->color, offs, sizeof(k->color));
    }
    k->depth_mul = o->depth_mul;
    k->mframe = (o->flags & BVM_F_MOTION) ? o->motion_tw.cur : 0.0f;
    if (s->stretch_on) {
        k->stretch_on = 1;
        k->stretch_a = s->stretch_a;
        k->stretch_b = s->stretch_b;
        k->stretch_f = s->stretch_f;
    }
    k->stretch_yc = s->stretch_yc;
    k->stretch_yd = s->stretch_yd;
    k->stretch_yx = s->stretch_yx;
    k->small_left = s->small_left;
    k->no_decals = s->no_decals;
    k->fullbright = s->fullbright;
    if (s->fit_kind) {
        k->fit_kind = s->fit_kind;
        memcpy(k->fit_p, s->fit_p, sizeof(k->fit_p));
    }
    if (s->panel_on) {
        k->panel_on = 1;
        k->panel_fx = s->panel_fx;
        k->panel_fy = s->panel_fy;
        k->panel_accent = s->panel_accent;
    }
    if (o->model == HEADER_MODEL) {
        k->header_bar_argb = s->header_bar_argb;
    }
    for (int i = 0; i < s->ovr_n && i < BSCENE_OVR_MAX; i++) {
        if (s->ovr[i].model == o->model) {
            k->ovr[k->ovr_n].node = s->ovr[i].node;
            k->ovr[k->ovr_n].poly = s->ovr[i].poly;
            k->ovr[k->ovr_n].argb = s->ovr[i].argb;
            k->ovr[k->ovr_n].lit = s->ovr[i].lit;
            k->ovr_n++;
        }
    }
}

#define RUN_MAX 128 /* longest strip sent in one piece */
static bscene_vtx run_v[RUN_MAX]; /* the strip being built in the polygon loop, with the mesh vertex of each corner */
static int run_i[RUN_MAX];
static int run_n;

/* One strip (or triangle) to a sink: as a strip if it takes them, else as its triangles. */
static void
emit_strip(const bscene_sink* sink, const bscene_vtx* v, int n, bscene_texref tex) {
    if (sink->strip) {
        sink->strip(sink->user, v, n, tex);
    } else {
        for (int k = 0; k + 2 < n; k++) {
            sink->triangle(sink->user, &v[k], tex);
        }
    }
}

static void
cap_store(const bscene_vtx* v, int n, bscene_texref tex) {
    if (cap_overflow) {
        return;
    }
    if (cache_runs_n >= CACHE_RUNS || cache_vpool_n + n > CACHE_VERTS) {
        cap_overflow = 1;
        return;
    }
    cached_run* r = &cache_runs[cache_runs_n++];
    r->first = cache_vpool_n;
    r->n = n;
    r->tex = tex;
    memcpy(&cache_vpool[cache_vpool_n], v, sizeof(bscene_vtx) * (size_t)n);
    cache_vpool_n += n;
}

static void
cap_triangle(void* user, const bscene_vtx v[3], bscene_texref tex) {
    (void)user;
    cap_store(v, 3, tex);
    cap_out->triangle(cap_out->user, v, tex);
}

static void
cap_strip(void* user, const bscene_vtx* v, int n, bscene_texref tex) {
    (void)user;
    cap_store(v, n, tex);
    emit_strip(cap_out, v, n, tex);
}

static void
cap_text(void* user, const bvm_obj* obj, float x, float y, float invw) {
    (void)user;
    if (cap_out->text) {
        cap_out->text(cap_out->user, obj, x, y, invw);
    }
}

static const bscene_sink cap_sink = {NULL, cap_triangle, cap_text, cap_strip, NULL};

/* Colours are worked out in floats as the BIOS does and packed with a float to *signed* int conversion
 * (ftrc, cheap on the SH-4; float to unsigned is a slow library call there). */
typedef struct {
    float a, r, g, b;
} fcolour;

static float
clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

/* The BIOS packs a lit colour with clamp to 0..1, times 255, truncate (0x8C0DF07C). */
static uint32_t
pack(fcolour c) {
    return ((uint32_t)(int)(clamp01(c.a) * 255.0f) << 24) | ((uint32_t)(int)(clamp01(c.r) * 255.0f) << 16)
         | ((uint32_t)(int)(clamp01(c.g) * 255.0f) << 8) | (uint32_t)(int)(clamp01(c.b) * 255.0f);
}

/* A material colour as the BIOS keeps it: ARGB bytes / 255 (0x8C0A1D08) plus the object's constant material.
 * The BIOS runs in offset-material mode, njControl3D(0x20) (merge at 0x8C094C52): diffuse += constant, and the
 * ambient colour is replaced by that diffuse, so the ambient chunks in the files never take part. */
static fcolour
material(uint32_t argb, const float* offs) {
    fcolour c = {(float)(argb >> 24) * (1.0f / 255.0f), (float)((argb >> 16) & 255) * (1.0f / 255.0f),
                 (float)((argb >> 8) & 255) * (1.0f / 255.0f), (float)(argb & 255) * (1.0f / 255.0f)};
    if (offs) {
        c.a += offs[0];
        c.r += offs[1];
        c.g += offs[2];
        c.b += offs[3];
    }
    return c;
}

/* The BIOS lit-vertex colour (0x8C098D60, directional light 0x8C0989D8):
 *     rgb = 0.5 * M.rgb (unless the strip ignores ambient) + 0.3 * d * M.rgb,   alpha = M.a
 * with d = max(0, -(L.N)), L = (0, 0, -1) in view space. */
static uint32_t
bios_lit(fcolour m, int ambient, float d) {
    float k = (ambient ? LIGHT_AMBIENT : 0.0f) + LIGHT_DIFFUSE * d;
    fcolour c = {m.a, m.r * k, m.g * k, m.b * k};
    return pack(c);
}

/* The specular term of a textured strip, the PVR offset colour (0x8C098968): 1.4 * spec.rgb * (d * d)^P[n], n = the
 * specular colour's alpha byte. Untextured strips never show it. Returns 0xFF000000 | rgb, 0 for none. */
static uint32_t
bios_offset(uint32_t specular, float d) {
    static const float P[17] = {0, 0.5f, 1, 1.5f, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128};
    int n = (int)(specular >> 24);
    float e = n < 17 ? P[n] : 128.0f, x = d * d;
    float k = 1.0f;
    if (d <= 0.0f) {
        return 0;
    }
    if (e > 0.0f) {
        int whole = (int)e;
        for (int i = 0; i < whole && k > 0.0005f; i++) {
            k *= x;
        }
        if (e - (float)whole > 0.0f) {
            k *= sqrtf(x);
        }
    }
    fcolour c = {1.0f, (float)((specular >> 16) & 255) * (LIGHT_SPECULAR / 255.0f) * k,
                 (float)((specular >> 8) & 255) * (LIGHT_SPECULAR / 255.0f) * k, (float)(specular & 255) * (LIGHT_SPECULAR / 255.0f) * k};
    return pack(c);
}

void
bscene_draw_panel(bscene* s, float x, float y, float w, float h, uint32_t accent, const bscene_sink* sink) {
    bscene_draw_panel_z(s, x, y, w, h, accent, BSCENE_PANEL_Z, sink);
}

void
bscene_draw_panel_z(bscene* s, float x, float y, float w, float h, uint32_t accent, float z, const bscene_sink* sink) {
    /* the model's corners sit at +-10 units; the panel is w/25 units half wide (decompile: panel_mesh_fit_rect) */
    float units_per_px = -z / 4000.0f;
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.flags = BVM_F_MODEL;
    o.model = BSCENE_PANEL_MODEL;
    o.pos[0] = (x + w / 2.0f - 320.0f) * units_per_px;
    o.pos[1] = (240.0f - (y + h / 2.0f)) * units_per_px;
    o.pos[2] = z;
    o.scale_tw[0].cur = o.scale_tw[1].cur = o.scale_tw[2].cur = -z / -BSCENE_PANEL_Z; /* the same size on screen at any depth */
    s->panel_on = 1;
    /* in the model's own units (it is scaled by z / BSCENE_PANEL_Z): as at the panel depth */
    s->panel_fx = w * (-BSCENE_PANEL_Z / 4000.0f) / 2.0f - 10.0f;
    s->panel_fy = h * (-BSCENE_PANEL_Z / 4000.0f) / 2.0f - 10.0f;
    s->panel_accent = accent;
    unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    bscene_draw_object(s, &o, sink);
    s->parts = saved;
    s->panel_on = 0;
}


/* The BIOS draws these objects at about 0.85 of the model's units (the plate: 11 units = 112 px at the File screen). */
#define FIT_SCALE 0.85f

void
bscene_draw_plate(bscene* s, float x, float y, float w, float h, float z, const bscene_sink* sink) {
    const float upp = -z / 4000.0f, pxu = FIT_SCALE / upp; /* pixels per model unit */
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.flags = BVM_F_MODEL;
    o.model = 18;
    o.pos[0] = (x + w / 2.0f - 320.0f) * upp;
    o.pos[1] = (240.0f - (y + h / 2.0f)) * upp + 1.5f * FIT_SCALE; /* the model's centre is at y = -1.5 */
    o.pos[2] = z;
    o.scale_tw[0].cur = o.scale_tw[1].cur = o.scale_tw[2].cur = FIT_SCALE;
    s->fit_kind = 1;
    s->fit_p[0] = w / 2.0f / pxu - 5.5f;
    s->fit_p[1] = h / 2.0f / pxu - 5.5f;
    unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    bscene_draw_object(s, &o, sink);
    s->parts = saved;
    s->fit_kind = 0;
}

#define GAUGE_MODEL 18
#define GAUGE_SCALE 1.274f /* the trough's own x scale; the bar hangs on it */

void
bscene_draw_gauge(bscene* s, float x, float cy, float w, float from, float to, int trough, uint32_t argb, float near, const bscene_sink* sink) {
    const float z = BSCENE_PANEL_Z, upp = -z / 4000.0f;
    nj_node* bar = bscene_node(s, GAUGE_MODEL, 2);
    if (!bar) {
        return;
    }
    const uint32_t eval = bar->eval; /* the plate's own bar is scaled to its card (fx_plate): here the vertices are moved instead */
    const float scl = bar->scl.x;
    bar->scl.x = 1.0f;
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.flags = BVM_F_MODEL;
    o.model = GAUGE_MODEL;
    o.depth_mul = near;
    o.pos[0] = (x + w / 2.0f - 320.0f) * upp;
    o.pos[1] = (240.0f - cy) * upp - 0.123f * FIT_SCALE; /* the gauge's middle in the model */
    o.pos[2] = z;
    o.scale_tw[0].cur = o.scale_tw[1].cur = o.scale_tw[2].cur = FIT_SCALE;
    s->fit_kind = 3;
    s->fit_p[0] = w * upp / FIT_SCALE / GAUGE_SCALE; /* the whole width in the trough's units */
    s->fit_p[1] = from;
    s->fit_p[2] = to;
    s->fit_p[3] = trough ? 1.0f : 0.0f;
    const int ovr_n = s->ovr_n;
    if (argb && s->ovr_n < BSCENE_OVR_MAX) {
        s->ovr[s->ovr_n].model = GAUGE_MODEL;
        s->ovr[s->ovr_n].node = 2;
        s->ovr[s->ovr_n].poly = 0;
        s->ovr[s->ovr_n].argb = argb;
        s->ovr[s->ovr_n].lit = 1;
        s->ovr_n++;
    }
    const unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    bscene_draw_object(s, &o, sink);
    s->parts = saved;
    s->ovr_n = ovr_n;
    s->fit_kind = 0;
    s->fit_p[2] = s->fit_p[3] = 0.0f;
    bar->scl.x = scl;
    bar->eval = eval;
}

#define GLASS_MODEL 9
#define GLASS_RX 3.71f /* half its width and height */
#define GLASS_RY 1.82f
#define GLASS_Z (-351.5625f) /* where the buttons are */

void
bscene_draw_glass(bscene* s, float x, float y, float w, float h, float round, int lit, uint32_t argb, float near, const bscene_sink* sink) {
    const float upp = -GLASS_Z / 4000.0f;
    const float k = h * upp * (round > 0.1f ? round : 0.1f) / (2.0f * GLASS_RY); /* the round ends' size */
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.flags = BVM_F_MODEL;
    o.model = o.texlist = GLASS_MODEL;
    o.depth_mul = near;
    o.pos[0] = (x + w / 2.0f - 320.0f) * upp;
    o.pos[1] = (240.0f - (y + h / 2.0f)) * upp;
    o.pos[2] = GLASS_Z;
    o.scale_tw[0].cur = o.scale_tw[1].cur = k;
    o.scale_tw[2].cur = 1.0f;
    if (lit) { /* as the script of a button lights it */
        static const float on[4] = {0.39f, 0.59f, 0.59f, -0.23f};
        o.flags |= BVM_F_COLOUR;
        memcpy(o.color, on, sizeof(on));
    }
    s->fit_kind = 4;
    s->fit_p[0] = w * upp / 2.0f / k - GLASS_RX;
    s->fit_p[1] = h * upp / 2.0f / k - GLASS_RY;
    const int ovr_n = s->ovr_n;
    if (argb && s->ovr_n < BSCENE_OVR_MAX) {
        s->ovr[s->ovr_n].model = GLASS_MODEL;
        s->ovr[s->ovr_n].node = 2;
        s->ovr[s->ovr_n].poly = 0;
        s->ovr[s->ovr_n].argb = argb;
        s->ovr[s->ovr_n].lit = 1;
        s->ovr_n++;
    }
    const unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    bscene_draw_object(s, &o, sink);
    s->parts = saved;
    s->ovr_n = ovr_n;
    s->fit_kind = 0;
}

void
bscene_draw_pointer(bscene* s, float x, float y, float h, float near, const bscene_sink* sink) {
    const float upp = -GLASS_Z / 4000.0f;
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.flags = BVM_F_MODEL | BVM_F_COLOUR;
    o.color[0] = 0.4f;   /* solid: in the date editor it lets a good third through, which is too pale on glass */
    o.rot[0] = 0x1000; /* leaning forward a little: head-on its light is the same all over and it looks flat */
    o.model = o.texlist = 35;
    o.depth_mul = near;
    o.pos[0] = (x - 320.0f) * upp;
    o.pos[1] = (240.0f - (y + h / 2.0f)) * upp;
    o.pos[2] = GLASS_Z;
    o.scale_tw[0].cur = o.scale_tw[1].cur = o.scale_tw[2].cur = h / 21.2f; /* its height there at scale 1, leaning */
    const unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    bscene_draw_object(s, &o, sink);
    s->parts = saved;
}

void
bscene_draw_progress(bscene* s, float x, float cy, float w, int progress, float near, const bscene_sink* sink) {
    const float z = -331.25f, upp = -z / 4000.0f; /* the depth and the mesh of script 0x3B */
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.mesh_cols = 16, o.mesh_rows = 4, o.mesh_cw = 16, o.mesh_ch = 4, o.mesh_mode = 5, o.mesh_tex = 0xC;
    o.var[0] = progress * 0xF00 / 1000;
    o.depth_mul = near;
    /* column 0 stays clear and fades into the first: most of that is let into w */
    o.scale_tw[0].cur = w * upp / (15.6f * 1.6f);
    o.scale_tw[1].cur = o.scale_tw[2].cur = 1.0f;
    o.pos[0] = (x + w / 2.0f - 320.0f) * upp - 0.32f * o.scale_tw[0].cur;
    o.pos[1] = (240.0f - cy) * upp;
    o.pos[2] = z;
    const unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    bscene_draw_object(s, &o, sink);
    s->parts = saved;
}

void
bscene_draw_frame(bscene* s, float x, float y, float w, float h, float row_y, float row_h, float z, const bscene_sink* sink) {
    const float upp = -z / 4000.0f, pxu = FIT_SCALE / upp;
    const float cy = y + h / 2.0f;
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.flags = BVM_F_MODEL;
    o.model = 15;
    o.pos[0] = (x + w / 2.0f - 320.0f) * upp;
    /* vertex y 17.5 (the middle of the body) with the node's offset of -4 sits on the rectangle's centre */
    o.pos[1] = (240.0f - cy) * upp - 13.5f * FIT_SCALE;
    o.pos[2] = z;
    o.scale_tw[0].cur = o.scale_tw[1].cur = o.scale_tw[2].cur = FIT_SCALE;
    s->fit_kind = 2;
    s->fit_p[0] = w / 2.0f / pxu - 26.8f;
    s->fit_p[1] = h / 2.0f / pxu - 6.5f;
    s->fit_p[2] = 17.5f - (row_y + row_h - cy) / pxu; /* the lower line: the row's bottom */
    s->fit_p[3] = 17.5f - (row_y - cy) / pxu;         /* the upper line: the row's top */
    unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    bscene_draw_object(s, &o, sink);
    s->parts = saved;
    s->fit_kind = 0;
}

/* The face of a row disc is a square with the picture mapped over it. Game pictures are square, so
 * the face is drawn as a circle (a fan inscribed in the square, same texture coordinates): the disc
 * keeps its round shape whatever the picture. */
#define BSCENE_ROUND_FACE_TEXLIST 0x1000
#define ROUND_SEGMENTS 20 /* a disc is about 40 px wide: more segments cost triangles and show nothing */
static void
draw_round_face(const nj_mesh* mesh, const nj_poly* poly, const nj_mat4* m, uint32_t argb, bscene_texref tex, const bscene_sink* sink) {
    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f, z = 0.0f;
    for (int i = 0; i < 6; i++) {
        const nj_vec3 p = mesh->verts[poly->corners[i].idx].pos;
        minx = p.x < minx ? p.x : minx;
        maxx = p.x > maxx ? p.x : maxx;
        miny = p.y < miny ? p.y : miny;
        maxy = p.y > maxy ? p.y : maxy;
        z = p.z;
    }
    float cx = (minx + maxx) / 2.0f, cy = (miny + maxy) / 2.0f, rx = (maxx - minx) / 2.0f, ry = (maxy - miny) / 2.0f;
    static float tcs[ROUND_SEGMENTS], tsn[ROUND_SEGMENTS];
    static int table_ok;
    if (!table_ok) {
        for (int i = 0; i < ROUND_SEGMENTS; i++) {
            float a = 6.2831853f * (float)i / ROUND_SEGMENTS;
            tcs[i] = cosf(a);
            tsn[i] = sinf(a);
        }
        table_ok = 1;
    }
    bscene_vtx pts[ROUND_SEGMENTS + 1];
    int ok[ROUND_SEGMENTS + 1];
    for (int i = 0; i <= ROUND_SEGMENTS; i++) {
        float cs = tcs[i % ROUND_SEGMENTS], sn = tsn[i % ROUND_SEGMENTS];
        nj_vec3 w = nj_mat_apply(m, (nj_vec3){cx + rx * cs, cy + ry * sn, z});
        ok[i] = bscene_project(w, &pts[i].x, &pts[i].y, &pts[i].invw);
        pts[i].u = 0.5f + 0.5f * cs;
        pts[i].v = 0.5f - 0.5f * sn;
        pts[i].argb = argb;
        pts[i].oargb = 0;
    }
    bscene_vtx c;
    nj_vec3 wc = nj_mat_apply(m, (nj_vec3){cx, cy, z});
    int cok = bscene_project(wc, &c.x, &c.y, &c.invw);
    c.u = c.v = 0.5f;
    c.argb = argb;
    c.oargb = 0;
    for (int i = 0; i < ROUND_SEGMENTS; i++) {
        bscene_vtx v[3] = {c, pts[i], pts[i + 1]};
        float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
        if (cok && ok[i] && ok[i + 1] && area < 0.0f) {
            sink->triangle(sink->user, v, tex);
        }
    }
}

void
bscene_draw_model(bscene* s, int model, float cx, float cy, float scale, const float rot_deg[3], const bscene_sink* sink) {
    bscene_draw_model_alpha(s, model, cx, cy, scale, rot_deg, 0.0f, 0.0f, sink);
}

void
bscene_draw_model_alpha(bscene* s, int model, float cx, float cy, float scale, const float rot_deg[3], float alpha_off, float dz, const bscene_sink* sink) {
    float units_per_px = -BSCENE_PANEL_Z / 4000.0f;
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.flags = BVM_F_MODEL;
    if (alpha_off != 0.0f) {
        o.flags |= BVM_F_COLOUR;
        o.color[0] = alpha_off;
    }
    o.model = model;
    o.texlist = model;
    o.pos[0] = (cx - 320.0f) * units_per_px;
    o.pos[1] = (240.0f - cy) * units_per_px;
    o.pos[2] = BSCENE_PANEL_Z - dz;
    o.scale_tw[0].cur = o.scale_tw[1].cur = o.scale_tw[2].cur = scale;
    for (int k = 0; k < 3; k++) {
        o.rot[k] = (int32_t)(rot_deg[k] * (65536.0f / 360.0f));
    }
    unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    s->flat_ghost = alpha_off < 0.0f;
    bscene_draw_object(s, &o, sink);
    s->flat_ghost = 0;
    s->parts = saved;
}

/* A grid mesh made by script ops 0x80..0x85 with deformer 5 (mesh_deform_mode5 0x8C0167AA): the copy box's
 * progress bar. cols x rows cells of (cw, ch) / 10 units; var0 = progress (256 a column): the middle rows of the
 * filled columns are opaque, the rest clear; colours cycle with var0 and the texture coordinates are noise
 * (rand() / 32768 * 0.1953) over GBIX texture `mesh_tex`. */
static uint32_t mesh_seed = 12345u;

static void
draw_grid_mesh(const bvm_obj* o, const nj_mat4* m, const float* offs, const bscene_sink* sink) {
    int cols = o->mesh_cols, rows = o->mesh_rows;
    if (cols < 1 || rows < 1 || cols > 32 || rows > 8 || o->mesh_mode != 5) {
        return;
    }
    int v = o->var[0], full = v / 256, part = (v % 256) * 255 / 256;
    static bscene_vtx vt[33][9];
    static int ok[33][9];
    for (int i = 0; i <= cols; i++) {
        for (int j = 0; j <= rows; j++) {
            nj_vec3 p = {(float)(i * o->mesh_cw - cols * o->mesh_cw / 2) / 10.0f, (float)(j * o->mesh_ch - rows * o->mesh_ch / 2) / 10.0f,
                         0.0f};
            bscene_vtx* x = &vt[i][j];
            ok[i][j] = bscene_project(nj_mat_apply(m, p), &x->x, &x->y, &x->invw);
            if (o->depth_mul > 0.0f) {
                x->invw *= o->depth_mul;
            }
            mesh_seed = mesh_seed * 1103515245u + 12345u;
            x->u = (float)((mesh_seed >> 16) & 0x7FFF) / 32768.0f * 0.1953f;
            mesh_seed = mesh_seed * 1103515245u + 12345u;
            x->v = (float)((mesh_seed >> 16) & 0x7FFF) / 32768.0f * 0.1953f;
            float r = 127.0f * sinf((float)(i * 1000 + v * 15) * (6.2831853f / 65536.0f)) + 127.0f;
            float g = 127.0f * cosf((float)(i * 2000 + v * 20) * (6.2831853f / 65536.0f)) + 127.0f;
            float b = 127.0f * sinf((float)(i * 3000 + v * 21 + 0x4000) * (6.2831853f / 65536.0f)) + 127.0f;
            int a = 0;
            if (j >= 1 && j <= 3 && i >= 1) {
                a = i <= full ? 255 : (i == full + 1 ? part : 0);
            }
            if (offs) {
                a += (int)(offs[0] * 255.0f);
                a = a < 0 ? 0 : (a > 255 ? 255 : a);
            }
            x->argb = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            x->oargb = 0;
        }
    }
    bscene_texref tex = {BSCENE_TEX_GBIX, o->mesh_tex, 0, 0};
    for (int i = 0; i < cols; i++) {
        for (int j = 0; j < rows; j++) {
            if (!(ok[i][j] && ok[i + 1][j] && ok[i][j + 1] && ok[i + 1][j + 1])) {
                continue;
            }
            bscene_vtx t1[3] = {vt[i][j], vt[i + 1][j], vt[i][j + 1]};
            bscene_vtx t2[3] = {vt[i + 1][j], vt[i + 1][j + 1], vt[i][j + 1]};
            sink->triangle(sink->user, t1, tex);
            sink->triangle(sink->user, t2, tex);
        }
    }
}

static float text_fade; /* bscene.fade of the scene drawn last, for bscene_text_alpha() */

float
bscene_text_alpha(const bvm_obj* o) {
    return (o->flags & BVM_F_FLAG17) ? 1.0f - text_fade : 1.0f;
}

nj_node*
bscene_node(bscene* s, int model, int node) {
    const nj_object* obj = get_model(s, model);
    return obj && node >= 0 && node < obj->count ? &obj->nodes[node] : NULL;
}

/* A window panel an object made with panel_create (popups, the copy box): model 39 with its corners moved out
 * by w / 25 - 10 and h / 25 - 10 units (panel_mesh_fit_rect 0x8C022500), at the object's place. */
static void
draw_object_panel(bscene* s, const bvm_obj* o, const bscene_sink* sink) {
    bvm_obj p = *o;
    p.flags = BVM_F_MODEL | (o->flags & BVM_F_FLAG17);
    p.model = p.texlist = BSCENE_PANEL_MODEL;
    unsigned saved = s->parts;
    s->parts = BSCENE_PART_MODEL;
    s->panel_on = 1;
    s->panel_fx = (float)o->panel_w / 25.0f - 10.0f;
    s->panel_fy = (float)o->panel_h / 25.0f - 10.0f;
    s->panel_accent = s->object_panel_accent ? s->object_panel_accent : 0xFFE0E0E0u;
    bscene_draw_object(s, &p, sink);
    s->panel_on = 0;
    s->parts = saved;
}

/* The object's own matrix: T * S * Rx * Ry * Rz, with the model's offset and scale (model_off, model_scale). */
static void
object_matrix(const bvm_obj* o, const float scl[3], nj_mat4* out) {
    const float mpos[3] = {o->pos[0] + o->model_off[0], o->pos[1] + o->model_off[1], o->pos[2] + o->model_off[2]};
    nj_mat_object(out, mpos, scl, o->rot);
}

/* Transform, project and light every vertex of a mesh once, into the scratch arrays; the polygons only index into
 * them. `m` is the mesh's node matrix in view space. */
static void
transform_mesh(const bscene* s, const nj_mesh* mesh, const nj_mat4* m) {
    /* Environment-mapped strips take u, v from the normal; work those out only if the mesh has one. */
    int any_env = 0;
    for (int p = 0; p < mesh->npolys; p++) {
        any_env |= mesh->polys[p].strip_flags & STRIP_ENV;
    }
    /* Transform and project every vertex once; triangles only index into this. */
    for (int i = 0; i < mesh->nverts; i++) {
        const nj_vertex* vx = &mesh->verts[i];
        scratch_vertex* sv = &scratch[i];
        sv->ok = 0;
        if (vx->valid) {
            nj_vec3 src = vx->pos;
            if (s->panel_on) { /* 37 vertices per corner: 0 top left, 1 top right, 2 bottom right, 3 bottom left */
                int q = i / 37;
                src.x += (q == 1 || q == 2) ? s->panel_fx : -s->panel_fx;
                src.y += (q == 2 || q == 3) ? s->panel_fy : -s->panel_fy;
            }
            if (s->fit_kind == 1 && mesh->nverts == 24) { /* the plate: its four corners apart (centre at y = -1.5) */
                src.x += src.x > 0.0f ? s->fit_p[0] : -s->fit_p[0];
                src.y += src.y > -1.5f ? s->fit_p[1] : -s->fit_p[1];
            } else if (s->fit_kind == 3) { /* the gauge: the trough as wide as asked, the bar over its part of it */
                src.x = mesh->nverts == 4 ? src.x / 5.0f * s->fit_p[0]
                                          : 2.56016f - s->fit_p[0] / 2.0f + (s->fit_p[1] + (src.x > 1.0f ? s->fit_p[2] - s->fit_p[1] : 0.0f)) * s->fit_p[0];
            } else if (s->fit_kind == 4) { /* the glass: its four quarters apart */
                src.x += src.x > 0.0f ? s->fit_p[0] : -s->fit_p[0];
                src.y += src.y > 0.0f ? s->fit_p[1] : -s->fit_p[1];
            } else if (s->fit_kind == 2 && mesh->nverts == 104) {
                /* the frame: the bottom tabs are flattened into the straight edge, the top and bottom corners move apart rigidly and
                 * the two groove lines (y 12.5 / 13.0 and 15.75 / 16.25) go to the borders of the selected row */
                if (i >= 40) {
                    src.y = src.z > 0.75f ? 11.5f : 11.0f;
                    src.x *= (26.8f + s->fit_p[0]) / 26.8f; /* inner points follow the width (a corner shift would cross them over when narrower) */
                } else {
                    src.x += src.x > 0.0f ? s->fit_p[0] : -s->fit_p[0];
                }
                if (src.y > 20.0f) {
                    src.y += s->fit_p[1];
                } else if (src.y < 12.4f) {
                    src.y -= s->fit_p[1];
                } else if (src.y < 14.4f) { /* the lower line */
                    src.y = s->fit_p[2] - (src.y < 12.75f ? 0.5f : 0.0f);
                } else { /* the upper line */
                    src.y = s->fit_p[3] + (src.y > 16.0f ? 0.5f : 0.0f);
                }
            }
            if (s->small_left && mesh->nverts == 23 && i < 13) { /* model 41: the left cap's outline points */
                /* corner arc of radius 1.0 as the right end's (offsets from the corner), then the straight edge */
                static const float arc[5][2] = {{0.0f, 0.0f}, {0.38f, 0.08f}, {0.71f, 0.29f}, {0.92f, 0.62f}, {1.0f, 1.0f}};
                const float xl = -30.75f, top = 2.75f;
                if (i >= 1 && i <= 5) {
                    src.x = xl + 1.0f - arc[i - 1][0];
                    src.y = top - arc[i - 1][1];
                } else if (i >= 7 && i <= 11) {
                    src.x = xl + 1.0f - arc[11 - i][0];
                    src.y = -(top - arc[11 - i][1]);
                } else if (i == 6) {
                    src.x = xl;
                }
            }
            if (s->stretch_on) {
                if (src.x > s->stretch_b) {
                    src.x = s->stretch_a + (s->stretch_b - s->stretch_a) * s->stretch_f + (src.x - s->stretch_b);
                } else if (src.x > s->stretch_a) {
                    src.x = s->stretch_a + (src.x - s->stretch_a) * s->stretch_f;
                }
            }
            if (s->stretch_yd != 0.0f) { /* grow the model along y: the middle band is scaled, the ends move along */
                float c = s->stretch_yc, d = s->stretch_yd;
                if (src.y <= c && src.y >= -c && src.x < s->stretch_yx + 0.2f) { /* the end point and its neighbours on one straight edge */
                    src.x = s->stretch_yx;
                }
                src.y = src.y > c ? src.y + d : (src.y < -c ? src.y - d : src.y * (c + d) / c);
            }
            nj_vec3 w = nj_mat_apply(m, src);
            sv->ok = (uint32_t)bscene_project(w, &sv->x, &sv->y, &sv->w);
            sv->w *= s->invw_mul;
            {
                /* 0x8C0989D8 with the light (0, 0, -1) in view space: d = max(0, nz) of the transformed normal,
                 * not renormalised (the object's scale counts) */
                float d = 1.0f;
                if (vx->has_nrm) {
                    d = m->m[2][0] * vx->nrm.x + m->m[2][1] * vx->nrm.y + m->m[2][2] * vx->nrm.z;
                    d = d > 0.0f ? d : 0.0f;
                }
                if (s->fit_kind == 2 && i >= 40) {
                    d = 0.85f * m->m[2][2]; /* the flattened tabs: lit like the face next to them, or the stretched fan shows a shaded wedge */
                }
                sv->d = s->fullbright ? 1.0f : d;
            }
            if (!any_env) {
                /* nothing reads scratch_env */
            } else if (vx->has_nrm) {
                /* the normal in view space picks the point of the picture (a sphere map) */
                float nx = m->m[0][0] * vx->nrm.x + m->m[0][1] * vx->nrm.y + m->m[0][2] * vx->nrm.z;
                float ny = m->m[1][0] * vx->nrm.x + m->m[1][1] * vx->nrm.y + m->m[1][2] * vx->nrm.z;
                float nz = m->m[2][0] * vx->nrm.x + m->m[2][1] * vx->nrm.y + m->m[2][2] * vx->nrm.z;
                float len = sqrtf(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6f) {
                    nx /= len;
                    ny /= len;
                }
                scratch_env[i].u = 0.5f + 0.5f * nx;
                scratch_env[i].v = 0.5f - 0.5f * ny;
            } else {
                scratch_env[i].u = scratch_env[i].v = 0.5f;
            }
        }
    }
}

/* The polygons of mesh `n` of the object's model, from the scratch arrays transform_mesh() filled. */
static void
draw_polys(const bscene* s, const bvm_obj* o, int n, const nj_mesh* mesh, const nj_mat4* m, const float* offs,
           const bscene_sink* sink) {
    for (int p = 0; p < mesh->npolys; p++) {
        const nj_poly* poly = &mesh->polys[p];
        if (s->no_decals && poly->tex == 0) { /* texture 0 of a button is its picture */
            continue;
        }
        bscene_texref tex = {BSCENE_TEX_NONE, 0, 0, 0};
        if (poly->tex >= 0) {
            tex.kind = BSCENE_TEX_TEXLIST;
            tex.a = o->texlist;
            tex.b = poly->tex;
            tex.uv = poly->tex_flags & (NJ_TEX_FLIP_U | NJ_TEX_FLIP_V | NJ_TEX_CLAMP_U | NJ_TEX_CLAMP_V);
        }
        if (s->flat_ghost && poly->tex >= 0) { /* the semi-transparent second copy shows past the first one's edges only: no pictures, but the ribbed sides plain */
            if (poly->tex != BMODEL_TEX_RIBS) {
                continue;
            }
            tex.kind = BSCENE_TEX_NONE;
        }
        uint32_t diffuse = poly->has_diffuse ? poly->diffuse : 0u;
        int forced = 0; /* a colour the scripts pick is shown as it is */
        uint32_t forced_argb = 0;
        for (int k = 0; k < s->ovr_n; k++) {
            if (s->ovr[k].model == o->model && s->ovr[k].node == n && s->ovr[k].poly == p) {
                if (s->ovr[k].lit) {
                    diffuse = s->ovr[k].argb;
                } else {
                    forced_argb = s->ovr[k].argb;
                    forced = 1;
                }
            }
        }
        if (!forced && s->header_bar_argb && o->model == HEADER_MODEL && poly->tex < 0) {
            forced_argb = s->header_bar_argb; /* dark mode: the bar's grey */
            forced = 1;
        }
        const fcolour mat = material(diffuse, offs);
        uint32_t poly_argb = poly->has_diffuse ? pack(mat) : 0;
        if (s->panel_on && p == 0) {
            poly_argb = s->panel_accent; /* the rim */
            forced = 1;
        } else if (forced) {
            poly_argb = forced_argb;
        }
        if (forced && offs && offs[0] != 0.0f) { /* the constant alpha still fades a forced colour */
            float a = (float)(poly_argb >> 24) + offs[0] * 255.0f;
            a = a < 0.0f ? 0.0f : (a > 255.0f ? 255.0f : a);
            poly_argb = (poly_argb & 0x00FFFFFFu) | ((uint32_t)a << 24);
        }
        if (poly->tex == 0 && o->texlist >= BSCENE_ROUND_FACE_TEXLIST && poly->has_uv && poly->ntris == 2) {
            draw_round_face(mesh, poly, m, poly_argb, tex, sink);
            continue;
        }
        int lit = !(poly->strip_flags & STRIP_IGNORE_LIGHT);
        const int amb_on = !(poly->strip_flags & STRIP_IGNORE_AMBIENT);
        const int spec_on = poly->tex >= 0 && poly->has_specular && !(poly->strip_flags & STRIP_IGNORE_SPECULAR);
        int cull = !(poly->strip_flags & STRIP_DOUBLE_SIDED);
        const int use_lit = lit && poly->has_diffuse && !forced && !s->fullbright;
        if (++lit_now == 0) { /* stamps wrapped: forget them all */
            for (int i = 0; i < MAX_MESH_VERTS; i++) {
                scratch[i].stamp = 0;
            }
            lit_now = 1;
        }
        run_n = 0;
        for (int t = 0; t < poly->ntris; t++) {
            bscene_vtx v[3];
            int ok = 1;
            for (int k = 0; k < 3 && ok; k++) {
                const nj_corner* c = &poly->corners[t * 3 + k];
                scratch_vertex* sv = &scratch[c->idx];
                ok = (int)sv->ok;
                v[k].x = sv->x;
                v[k].y = sv->y;
                v[k].invw = sv->w;
                if (poly->strip_flags & STRIP_ENV) {
                    v[k].u = scratch_env[c->idx].u;
                    v[k].v = scratch_env[c->idx].v;
                } else {
                    v[k].u = c->u;
                    v[k].v = c->v;
                }
                uint32_t base = poly_argb;
                if (!poly->has_diffuse) {
                    const nj_vertex* vx = &mesh->verts[c->idx];
                    base = pack(material(vx->has_col ? vx->col : 0xFFFFFFFFu, offs));
                }
                v[k].oargb = 0;
                if (use_lit && mesh->verts[c->idx].has_nrm) {
                    if (sv->stamp != lit_now) {
                        sv->stamp = lit_now;
                        sv->argb = bios_lit(mat, amb_on, sv->d);
                        sv->oargb = spec_on ? bios_offset(poly->specular, sv->d) : 0;
                    }
                    v[k].argb = sv->argb;
                    v[k].oargb = sv->oargb;
                } else {
                    v[k].argb = base;
                }
            }
            if (ok && cull) {
                /* Front faces are counter-clockwise in view space (all the menu models are
                 * wound that way); the screen's y axis points down, so they come out with
                 * a negative area here. Back faces are not drawn. */
                float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
                ok = area < 0.0f;
            }
            if (ok) {
                /* the strip handler of the BIOS (0x8C0CAD88) sends strips: a triangle that shares the last two
                 * vertices of the one before goes on the same strip */
                const nj_corner* tc = &poly->corners[t * 3];
                int a = -1, b = -1;
                if (run_n >= 3 && run_n < RUN_MAX) {
                    for (int k = 0; k < 3; k++) {
                        if (a < 0 && tc[k].idx == run_i[run_n - 2] && v[k].u == run_v[run_n - 2].u && v[k].v == run_v[run_n - 2].v) {
                            a = k;
                        } else if (b < 0 && tc[k].idx == run_i[run_n - 1] && v[k].u == run_v[run_n - 1].u && v[k].v == run_v[run_n - 1].v) {
                            b = k;
                        }
                    }
                }
                if (a >= 0 && b >= 0) {
                    run_v[run_n] = v[3 - a - b];
                    run_i[run_n++] = tc[3 - a - b].idx;
                } else {
                    if (run_n >= 3) {
                        emit_strip(sink, run_v, run_n, tex);
                    }
                    for (int k = 0; k < 3; k++) {
                        run_v[k] = v[k];
                        run_i[k] = tc[k].idx;
                    }
                    run_n = 3;
                }
            }
        }
        if (run_n >= 3) {
            emit_strip(sink, run_v, run_n, tex);
            run_n = 0;
        }
    }
}

/* The selected card's motion for a model of one node (a controller or what else is in a slot: this app's): what it does to the card's body, node 1. */
static int
one_node_motion(bscene* s, const bvm_obj* o, const nj_object* obj, nj_motion* out) {
    const nj_motion* all = o->motion == BSCENE_MOTION_SELECTED && obj->count == 1 ? get_motion(s, o->model, o->motion, 2) : NULL;
    if (!all || all->count < 2) {
        return 0;
    }
    *out = *all;
    out->nodes++;
    out->count = 1;
    return 1;
}

void
bscene_body_scale(bscene* s, int model, int motion, float frame, float out[3]) {
    const nj_motion* all = get_motion(s, model, motion, 2);
    out[0] = out[1] = out[2] = 1.0f;
    if (all && all->count >= 2) {
        nj_node still = {0};
        still.scl = (nj_vec3){1.0f, 1.0f, 1.0f};
        still.parent = -1;
        const nj_object one = {1, &still};
        const nj_motion body = {all->frames, all->spline, 1, all->nodes + 1};
        nj_mat4 m;
        nj_object_pose(&one, &body, frame, &m);
        for (int i = 0; i < 3; i++) {
            out[i] = m.m[i][i];
        }
    }
}

/* The model of an object: every visible mesh of it, posed by the object's motion. */
static void
draw_model(bscene* s, const bvm_obj* o, const nj_mat4* obj_m, const float* offs, const bscene_sink* sink) {
    const nj_object* obj = get_model(s, o->model);
    if (!obj) {
        return;
    }
    nj_motion body;
    const nj_motion* mo = !(o->flags & BVM_F_MOTION) ? NULL : one_node_motion(s, o, obj, &body) ? &body : get_motion(s, o->model, o->motion, obj->count);
    nj_mat4* world = s->pose;
    nj_object_pose(obj, mo, o->motion_tw.cur, world);
    s->invw_mul = o->depth_mul > 0.0f ? o->depth_mul : 1.0f;
    for (int n = 0; n < obj->count; n++) {
        const nj_mesh* mesh = obj->nodes[n].mesh;
        if (!mesh || (obj->nodes[n].eval & NJ_EVAL_HIDE) || (s->fit_kind && s->fit_kind < 3 && n > 0) || (s->fit_kind == 4 && n != 2)) {
            continue;
        }
        if (s->fit_kind == 3 && (n == 0 || (n == 1 && s->fit_p[3] == 0.0f) || (n == 2 && s->fit_p[2] <= s->fit_p[1]))) {
            continue;
        }
        nj_mat4 m;
        nj_mat_mul(&m, obj_m, &world[n]);
        transform_mesh(s, mesh, &m);
        draw_polys(s, o, n, mesh, &m, offs, sink);
    }
}

/* Send the kept triangles of a drawing state again. 0 if it is not in the cache. */
static int
cache_replay(const draw_key* key, uint32_t hash, const bscene_sink* sink) {
    for (int i = 0; i < cache_entry_n; i++) {
        const cache_entry* e = &cache_entries[i];
        if (cache_hash[i] == hash && e->valid && !memcmp(&e->key, key, KEY_BYTES(key))) {
            for (int t = 0; t < e->count; t++) {
                const cached_run* cr = &cache_runs[e->first + t];
                emit_strip(sink, &cache_vpool[cr->first], cr->n, cr->tex);
            }
            return 1;
        }
    }
    return 0;
}

/* Draw the model and keep its triangles under `key` (if they fit; the pool is emptied first when it is nearly full). */
static void
draw_model_captured(bscene* s, const bvm_obj* o, const nj_mat4* obj_m, const float* offs, const draw_key* key, uint32_t hash,
                    const bscene_sink* sink) {
    if (cache_entry_n >= CACHE_ENTRIES || cache_runs_n > CACHE_RUNS - 128 || cache_vpool_n > CACHE_VERTS - 1024) {
        cache_flush();
    }
    cache_entry* ce = &cache_entries[cache_entry_n++];
    memcpy(&ce->key, key, KEY_BYTES(key));
    cache_hash[ce - cache_entries] = hash;
    ce->valid = 0;
    ce->first = cache_runs_n;
    cap_out = sink;
    cap_first_run = cache_runs_n;
    cap_first_vtx = cache_vpool_n;
    cap_overflow = 0;
    draw_model(s, o, obj_m, offs, &cap_sink);
    if (cap_overflow) {
        cache_entry_n--; /* did not fit: drawn, but not kept */
        cache_runs_n = cap_first_run;
        cache_vpool_n = cap_first_vtx;
    } else {
        ce->count = cache_runs_n - cap_first_run;
        ce->valid = 1;
    }
}

void
bscene_draw_object(bscene* s, const bvm_obj* o, const bscene_sink* sink) {
    if (!o->active || (o->flags & BVM_F_HIDE)) {
        return;
    }
    text_fade = s->fade;
    const int models = (s->parts & BSCENE_PART_MODEL) != 0;
    if (models && (o->flags & BVM_F_PANEL) && o->panel_w > 0 && o->panel_h > 0) {
        draw_object_panel(s, o, sink);
    }
    const int has_model = models && (o->flags & BVM_F_MODEL);
    const int has_grid = models && o->mesh_cols > 0 && o->mesh_mode == 5;
    const int has_text = (s->parts & BSCENE_PART_TEXT) && (o->flags & BVM_F_TEXT) && o->text_w > 0 && o->text_h > 0 && sink->text;
    if (!has_model && !has_grid && !has_text) {
        return; /* nothing of it in this pass (every object comes by once per pass) */
    }

    const float ms = o->model_scale > 0.0f ? o->model_scale : 1.0f;
    const float scl[3] = {o->scale_tw[0].cur * ms, o->scale_tw[1].cur * ms, o->scale_tw[2].cur * ms};
    /* constant material (a, r, g, b offsets), and the screen transition's fade */
    float eoff[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float* offs = NULL;
    if (o->flags & BVM_F_COLOUR) {
        memcpy(eoff, o->color, sizeof(eoff));
        offs = eoff;
    }
    if ((o->flags & BVM_F_FLAG17) && s->fade > 0.0f) {
        eoff[0] -= s->fade;
        offs = eoff;
    }

    /* The matrix costs three rotations: it is only built when something is really transformed (not for a model that
     * comes out of the cache). */
    nj_mat4 obj_m;
    int have_m = 0;

    if (has_model) {
        draw_key key;
        uint32_t hash = 0;
        int replayed = 0;
        if (!cache_disabled) {
            make_key(s, o, scl, offs, &key);
            hash = key_hash(&key);
            replayed = cache_replay(&key, hash, sink);
        }
        if (!replayed) {
            object_matrix(o, scl, &obj_m);
            have_m = 1;
            /* only a state that is drawn a second time is kept: one that changes every frame would only fill the pool */
            if (!cache_disabled && seen_before(hash)) {
                draw_model_captured(s, o, &obj_m, offs, &key, hash, sink);
            } else {
                draw_model(s, o, &obj_m, offs, sink);
            }
        }
    }
    if (has_grid) {
        if (!have_m) {
            object_matrix(o, scl, &obj_m);
            have_m = 1;
        }
        draw_grid_mesh(o, &obj_m, offs, sink);
    }
    if (has_text) {
        /* text_surface_draw (0x8C014D78) projects the surface's offset through the object's matrix: the offset is scaled
         * and turned with the object, then moved to its place. A model that was moved or resized for its icon (model_off,
         * model_scale) leaves its caption where it was: the model may turn, the caption does not. */
        nj_mat4 text_m;
        const nj_mat4* tm = &obj_m;
        if (o->model_scale > 0.0f || o->model_off[0] != 0.0f || o->model_off[1] != 0.0f || o->model_off[2] != 0.0f) {
            const float tscl[3] = {o->scale_tw[0].cur, o->scale_tw[1].cur, o->scale_tw[2].cur};
            const int32_t still[3] = {0, 0, 0};
            nj_mat_object(&text_m, o->pos, tscl, still);
            tm = &text_m;
        } else if (!have_m) {
            object_matrix(o, scl, &obj_m);
        }
        nj_vec3 anchor = nj_mat_apply(tm, (nj_vec3){o->text_off[0], o->text_off[1], 0.0f});
        float sx, sy, iw;
        if (bscene_project(anchor, &sx, &sy, &iw)) {
            sink->text(sink->user, o, sx, sy, iw);
        }
    }
}

void
bscene_draw_objects(bscene* s, const bvm* vm, const bscene_sink* sink) {
    for (int i = 0; i < vm->count; i++) {
        bscene_draw_object(s, &vm->objs[vm->order[i]], sink);
    }
}

static uint32_t background_tint = 0xFFFFFFu;
static int background_recoloured;

void
bscene_set_background_recoloured(int on) {
    background_recoloured = on;
}

void
bscene_set_background_tint(uint32_t rgb) {
    background_tint = rgb ? (rgb & 0xFFFFFFu) : 0xFFFFFFu;
}

uint32_t
bscene_background_tint(void) {
    return background_tint;
}

/* c * t / 255 for two bytes, without the division (a library call on the SH-4): exact for every pair. */
static inline uint32_t
mul255(uint32_t c, uint32_t t) {
    uint32_t n = c * t;
    return (n + 1u + (n >> 8)) >> 8;
}

static uint32_t
tinted(uint32_t argb) {
    if (background_recoloured) {
        const uint32_t y = (54 * ((argb >> 16) & 0xFF) + 183 * ((argb >> 8) & 0xFF) + 19 * (argb & 0xFF)) >> 8;
        argb = (argb & 0xFF000000u) | y << 16 | y << 8 | y;
    }
    if (background_tint == 0xFFFFFFu) {
        return argb;
    }
    uint32_t r = mul255((argb >> 16) & 0xFF, (background_tint >> 16) & 0xFF);
    uint32_t g = mul255((argb >> 8) & 0xFF, (background_tint >> 8) & 0xFF);
    uint32_t b = mul255(argb & 0xFF, background_tint & 0xFF);
    return (argb & 0xFF000000u) | r << 16 | g << 8 | b;
}

/* One background mesh. Every grid point is turned into a screen vertex once; a column of cells is then one zigzag
 * strip down the grid (point (i, j), (i + 1, j), (i, j + 1), ...: triangle 2j is the upper left half of cell j,
 * 2j + 1 its lower right half, the same triangles in the same order as cell by cell). Much of the swirl is fully
 * transparent: those triangles are not sent, the strip is cut around them. */
static void
draw_mesh(const dcbg_mesh* m, const dcbg_obj* o, const bscene_sink* sink) {
    enum { MAX_POINTS = (DCBG_MAX_COLS + 1) * (DCBG_MAX_ROWS + 1) };
    dcbg_vertex out[MAX_POINTS];
    bscene_vtx column[2 * (DCBG_MAX_ROWS + 1)];
    uint8_t shown[2 * (DCBG_MAX_ROWS + 1)]; /* the point has some alpha */
    dcbg_project(m, o, out);
    const int stride = m->rows + 1, len = 2 * stride;
    bscene_texref tex = {m->tex ? BSCENE_TEX_GBIX : BSCENE_TEX_NONE, m->tex, 0, 0};
    for (int i = 0; i < m->cols; i++) {
        for (int k = 0; k < len; k++) {
            const dcbg_vertex* src = &out[(i + (k & 1)) * stride + (k >> 1)];
            bscene_vtx* v = &column[k];
            v->x = src->sx;
            v->y = src->sy;
            v->invw = src->invw;
            v->u = src->u;
            v->v = src->v;
            v->argb = tinted(src->argb);
            v->oargb = 0;
            shown[k] = (src->argb >> 24) != 0;
        }
        int first = -1; /* first triangle of the run being collected */
        for (int t = 0; t + 2 < len; t++) {
            if (shown[t] | shown[t + 1] | shown[t + 2]) {
                if (first < 0) {
                    first = t;
                }
            } else if (first >= 0) {
                emit_strip(sink, &column[first], t - first + 2, tex);
                first = -1;
            }
        }
        if (first >= 0) {
            emit_strip(sink, &column[first], len - first, tex);
        }
    }
}

void
bscene_draw_background(const dcbg_state* bg, const bscene_sink* sink) {
    draw_mesh(&bg->swirl, &bg->swirl_obj, sink); /* object 0x120, drawn first (higher priority value) */
    draw_mesh(&bg->water, &bg->water_obj, sink); /* object 0x121 */
}

/* ---- translucent sorting (see bscene_sort_begin) ----------------------------------------------- */

typedef struct {
    bscene_vtx v[3];
    bscene_texref tex;
} sort_tri;

static sort_tri sort_buf[BSCENE_SORT_MAX];
/* Each triangle's depth as a number whose unsigned order is the float order (sort_keyof), with the triangle's index, sorted
 * by a stable radix sort (four passes of 8 bits): the same order as comparing the floats, ties in the order the triangles came
 * in, without qsort's comparison calls (a few milliseconds a frame for the main menu's 2800 triangles on the SH4). */
static uint32_t sort_k[2][BSCENE_SORT_MAX];
static uint16_t sort_i[2][BSCENE_SORT_MAX];
static int sort_n;
static const bscene_sink* sort_out;
static bscene_sink sort_sink;

static uint32_t
sort_keyof(float f) {
    uint32_t u;
    if (f == 0.0f) {
        f = 0.0f; /* -0 sorts as +0, as the float comparison has them equal */
    }
    memcpy(&u, &f, sizeof(u));
    return (u & 0x80000000u) ? ~u : (u | 0x80000000u);
}

static void
sort_triangle(void* user, const bscene_vtx v[3], bscene_texref tex) {
    (void)user;
    if (sort_n >= BSCENE_SORT_MAX) {
        sort_out->triangle(sort_out->user, v, tex);
        return;
    }
    sort_tri* t = &sort_buf[sort_n];
    memcpy(t->v, v, sizeof(t->v));
    t->tex = tex;
    sort_k[0][sort_n] = sort_keyof(v[0].invw + v[1].invw + v[2].invw); /* larger 1/w = nearer: far first */
    sort_i[0][sort_n] = (uint16_t)sort_n;
    sort_n++;
}

static void
sort_text(void* user, const bvm_obj* obj, float x, float y, float invw) {
    (void)user;
    if (sort_out->text) {
        sort_out->text(sort_out->user, obj, x, y, invw);
    }
}

const bscene_sink*
bscene_sort_begin(const bscene_sink* out) {
    sort_out = out;
    sort_n = 0;
    sort_sink.user = NULL;
    sort_sink.triangle = sort_triangle;
    sort_sink.text = sort_text;
    return &sort_sink;
}

void
bscene_sort_end(void) {
    int from = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        uint32_t count[257];
        memset(count, 0, sizeof(count));
        for (int i = 0; i < sort_n; i++) {
            count[((sort_k[from][i] >> shift) & 255u) + 1]++;
        }
        if (sort_n == 0 || count[((sort_k[from][0] >> shift) & 255u) + 1] == (uint32_t)sort_n) {
            continue; /* every key has the same byte here: nothing moves */
        }
        for (int b = 0; b < 256; b++) {
            count[b + 1] += count[b];
        }
        for (int i = 0; i < sort_n; i++) {
            const uint32_t d = count[(sort_k[from][i] >> shift) & 255u]++;
            sort_k[1 - from][d] = sort_k[from][i];
            sort_i[1 - from][d] = sort_i[from][i];
        }
        from = 1 - from;
    }
    for (int i = 0; i < sort_n; i++) {
        const sort_tri* t = &sort_buf[sort_i[from][i]];
        sort_out->triangle(sort_out->user, t->v, t->tex);
    }
    sort_n = 0;
}
