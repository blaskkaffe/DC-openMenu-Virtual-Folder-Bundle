/*
 * bios_lcd: a model as a small black and white picture, see bios_lcd.h.
 *
 * The model is drawn SS times as large with a depth buffer. From that picture come the covered pixels, the outline, the inner edges (a
 * jump in depth or a bend of the surface between neighbours) and the shade, which are then brought down to the size of the screen.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "bios_lcd.h"

#ifndef BLCD_SS
#define BLCD_SS 4
#endif
#define SS BLCD_SS

#define SHADE_FLOOR 0.35f /* surfaces that are lit more than 1 - this stay empty */
#define SHADE_GAIN 0.85f  /* the darkest dots */
#define EDGE_BEND 0.55f   /* cosine between two neighbours' normals */
#define EDGE_STEP 0.06f   /* step in depth, of the model's depth */
#define EDGE_DOTS 0.45f   /* the inner edges are dotted */

/* fminf / fmaxf are calls that look for NaN first */
static inline float
min2(float a, float b) {
    return a < b ? a : b;
}

static inline float
max2(float a, float b) {
    return a > b ? a : b;
}

typedef struct pix {
    float z;
    int8_t n[3]; /* the normal, 127 = 1 */
    uint8_t lit; /* 0..255 */
} pix;

static const uint8_t bayer[8][8] = {
    {0, 32, 8, 40, 2, 34, 10, 42},  {48, 16, 56, 24, 50, 18, 58, 26}, {12, 44, 4, 36, 14, 46, 6, 38},  {60, 28, 52, 20, 62, 30, 54, 22},
    {3, 35, 11, 43, 1, 33, 9, 41},  {51, 19, 59, 27, 49, 17, 57, 25}, {15, 47, 7, 39, 13, 45, 5, 37},  {63, 31, 55, 23, 61, 29, 53, 21},
};

int
blcd_dither(int x, int y, float ink) {
    return ink * 64.0f > (float)bayer[y & 7][x & 7];
}

typedef struct vtx {
    nj_vec3 p, n;
    float lit;
} vtx;

/* All corners of the object in one list, each node by its place in the rest position; -1 if there is nothing */
static int
collect(const nj_object* obj, vtx** out_v, int* out_n) {
    nj_mat4* world = malloc(sizeof(nj_mat4) * (size_t)(obj->count > 0 ? obj->count : 1));
    int n = 0, any = 0;
    vtx* v;
    nj_vec3 lo = {1e30f, 1e30f, 1e30f}, hi = {-1e30f, -1e30f, -1e30f};

    if (!world) {
        return -1;
    }
    for (int i = 0; i < obj->count; i++) {
        n += obj->nodes[i].mesh ? obj->nodes[i].mesh->nverts : 0;
    }
    v = calloc((size_t)(n > 0 ? n : 1), sizeof(vtx));
    if (!v || !n) {
        free(v);
        free(world);
        return -1;
    }
    nj_object_pose(obj, NULL, 0.0f, world);
    for (int i = 0, base = 0; i < obj->count; i++) {
        const nj_mesh* m = obj->nodes[i].mesh;
        if (!m) {
            continue;
        }
        for (int k = 0; k < m->nverts; k++) {
            v[base + k].p = nj_mat_apply(&world[i], m->verts[k].pos);
        }
        for (int p = 0; p < m->npolys && !(obj->nodes[i].eval & NJ_EVAL_HIDE); p++) {
            for (int c = 0; c < m->polys[p].ntris * 3; c++) {
                const nj_vec3 q = v[base + m->polys[p].corners[c].idx].p;
                lo.x = min2(lo.x, q.x), lo.y = min2(lo.y, q.y), lo.z = min2(lo.z, q.z);
                hi.x = max2(hi.x, q.x), hi.y = max2(hi.y, q.y), hi.z = max2(hi.z, q.z);
                any = 1;
            }
        }
        base += m->nverts;
    }
    free(world);
    float r = any ? max2(hi.x - lo.x, max2(hi.y - lo.y, hi.z - lo.z)) * 0.5f : 0.0f;
    if (r <= 0.0f) {
        free(v);
        return -1;
    }
    for (int i = 0; i < n; i++) { /* the middle at 0, the longest side from -1 to 1 */
        v[i].p.x = (v[i].p.x - (lo.x + hi.x) * 0.5f) / r;
        v[i].p.y = (v[i].p.y - (lo.y + hi.y) * 0.5f) / r;
        v[i].p.z = (v[i].p.z - (lo.z + hi.z) * 0.5f) / r;
    }
    *out_v = v;
    *out_n = n;
    return 0;
}

/* Runs `f` over the triangles of the object: its three corners and whether its material is the dark one */
typedef void (*tri_fn)(void* ctx, vtx* a, vtx* b, vtx* c, int dark);
static void
each_tri(const nj_object* obj, vtx* v, int dark_poly, tri_fn f, void* ctx) {
    for (int i = 0; i < obj->count; i++) {
        const nj_mesh* m = obj->nodes[i].mesh;
        if (!m) {
            continue;
        }
        for (int p = 0; p < m->npolys && !(obj->nodes[i].eval & NJ_EVAL_HIDE); p++) {
            const nj_corner* c = m->polys[p].corners;
            for (int t = 0; t < m->polys[p].ntris; t++, c += 3) {
                f(ctx, &v[c[0].idx], &v[c[1].idx], &v[c[2].idx], p == dark_poly);
            }
        }
        v += m->nverts;
    }
}

/* Normals of the corners from the faces around them, the larger the face the more */
static void
add_normal(void* ctx, vtx* a, vtx* b, vtx* c, int dark) {
    const float ux = b->p.x - a->p.x, uy = b->p.y - a->p.y, uz = b->p.z - a->p.z;
    const float wx = c->p.x - a->p.x, wy = c->p.y - a->p.y, wz = c->p.z - a->p.z;
    const nj_vec3 n = {uy * wz - uz * wy, uz * wx - ux * wz, ux * wy - uy * wx};
    vtx* k[3] = {a, b, c};
    (void)dark;

    *(float*)ctx += n.x * a->p.x + n.y * a->p.y + n.z * a->p.z; /* six times the volume, if the faces look outwards */
    for (int i = 0; i < 3; i++) {
        k[i]->n.x += n.x, k[i]->n.y += n.y, k[i]->n.z += n.z;
    }
}

typedef struct canvas {
    pix* px;
    int w, h;
} canvas;

static void
draw_tri(void* ctx, vtx* a, vtx* b, vtx* c, int dark) {
    const canvas* cv = ctx;
    const float den = (b->p.y - c->p.y) * (a->p.x - c->p.x) + (c->p.x - b->p.x) * (a->p.y - c->p.y);
    if (fabsf(den) < 1e-9f) {
        return;
    }
    int x0 = (int)floorf(min2(a->p.x, min2(b->p.x, c->p.x))), x1 = (int)ceilf(max2(a->p.x, max2(b->p.x, c->p.x)));
    int y0 = (int)floorf(min2(a->p.y, min2(b->p.y, c->p.y))), y1 = (int)ceilf(max2(a->p.y, max2(b->p.y, c->p.y)));
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > cv->w - 1 ? cv->w - 1 : x1, y1 = y1 > cv->h - 1 ? cv->h - 1 : y1;

    const float inv = 1.0f / den;
    const float adx = (b->p.y - c->p.y) * inv, ady = (c->p.x - b->p.x) * inv;
    const float bdx = (c->p.y - a->p.y) * inv, bdy = (a->p.x - c->p.x) * inv;
    for (int y = y0; y <= y1; y++) {
        const float fy = (float)y - c->p.y;
        float fx = (float)x0 - c->p.x, wa = adx * fx + ady * fy, wb = bdx * fx + bdy * fy;
        pix* q = &cv->px[y * cv->w + x0];
        for (int x = x0; x <= x1; x++, q++, wa += adx, wb += bdx) {
            const float wc = 1.0f - wa - wb;
            if (wa < -0.001f || wb < -0.001f || wc < -0.001f) {
                continue;
            }
            const float z = wa * a->p.z + wb * b->p.z + wc * c->p.z;
            if (z <= q->z) {
                continue;
            }
            const float lit = (wa * a->lit + wb * b->lit + wc * c->lit) * (dark ? 0.25f : 1.0f);
            q->z = z;
            q->n[0] = (int8_t)(127.0f * (wa * a->n.x + wb * b->n.x + wc * c->n.x));
            q->n[1] = (int8_t)(127.0f * (wa * a->n.y + wb * b->n.y + wc * c->n.y));
            q->n[2] = (int8_t)(127.0f * (wa * a->n.z + wb * b->n.z + wc * c->n.z));
            q->lit = (uint8_t)(255.0f * (lit > 1.0f ? 1.0f : lit));
        }
    }
}

#define EMPTY -1e9f

/* Is there an inner edge between the two? */
static int
bend(const pix* a, const pix* b, float step) {
    if (a->z == EMPTY || b->z == EMPTY) {
        return 0;
    }
    return fabsf(a->z - b->z) > step || a->n[0] * b->n[0] + a->n[1] * b->n[1] + a->n[2] * b->n[2] < (int)(EDGE_BEND * 127.0f * 127.0f);
}

/* The big picture brought down to the screen's size */
static void
shrink(const canvas* cv, const blcd_style* st, uint64_t bits[], uint64_t cover[]) {
    float lo = 1e9f, hi = EMPTY;
    for (int i = 0; i < cv->w * cv->h; i++) {
        if (cv->px[i].z != EMPTY) {
            lo = min2(lo, cv->px[i].z), hi = max2(hi, cv->px[i].z);
        }
    }
    const float step = EDGE_STEP * (hi - lo);
    const int w = cv->w, h = cv->h;

    for (int y = 0; y < st->h; y++) {
        bits[y] = cover[y] = 0;
        for (int x = 0; x < st->w; x++) {
            int covered = 0, rim = 0, inner = 0;
            float ink = 0.0f;
            for (int sy = y * SS; sy < (y + 1) * SS; sy++) {
                for (int sx = x * SS; sx < (x + 1) * SS; sx++) {
                    const pix* p = &cv->px[sy * w + sx];
                    if (p->z == EMPTY) {
                        continue;
                    }
                    covered++;
                    rim |= sx == 0 || sx == w - 1 || sy == 0 || sy == h - 1 || p[-1].z == EMPTY || p[1].z == EMPTY || p[-w].z == EMPTY || p[w].z == EMPTY;
                    if (st->outline) {
                        continue;
                    }
                    inner = inner || (sx < w - 1 && bend(p, p + 1, step)) || (sy < h - 1 && bend(p, p + w, step)) || (sx < w - 1 && sy < h - 1 && bend(p, p + w + 1, step)) ||
                            (sx > 0 && sy < h - 1 && bend(p, p + w - 1, step));
                    const float shade = 1.0f - (float)p->lit / 255.0f - SHADE_FLOOR;
                    ink += shade > 0.0f ? shade * (SHADE_GAIN / (1.0f - SHADE_FLOOR)) : 0.0f;
                }
            }
            if (!covered) {
                continue;
            }
            cover[y] |= 1ull << x;
            if (!st->outline && (rim || (inner && blcd_dither(x, y, EDGE_DOTS)) || blcd_dither(x, y, ink * (float)covered / (float)(SS * SS * SS * SS)))) {
                bits[y] |= 1ull << x;
            }
        }
    }
    if (st->outline) { /* one pixel wide, around the holes too */
        const uint64_t all = (st->w < 64 ? 1ull << st->w : 0ull) - 1ull;
        for (int y = 0; y < st->h; y++) {
            const uint64_t c = cover[y], up = y > 0 ? cover[y - 1] : 0, down = y < st->h - 1 ? cover[y + 1] : 0;
            bits[y] = c & ~(up & down & (c << 1) & (c >> 1)) & all;
        }
    }
}

int
blcd_draw(const nj_object* obj, const blcd_style* st, uint64_t bits[], uint64_t cover[]) {
    vtx* v = NULL;
    int n = 0;
    float volume = 0.0f;
    canvas cv = {NULL, st->w * SS, st->h * SS};

    if (st->w < 1 || st->h < 1 || st->w > BLCD_MAX_W || st->h > BLCD_MAX_H || collect(obj, &v, &n) != 0) {
        return -1;
    }
    cv.px = malloc(sizeof(pix) * (size_t)(cv.w * cv.h));
    if (!cv.px) {
        free(v);
        return -1;
    }
    for (int i = 0; i < cv.w * cv.h; i++) {
        cv.px[i].z = EMPTY;
    }
    each_tri(obj, v, -1, add_normal, &volume);

    const float cy = cosf(st->yaw), sy = sinf(st->yaw), cx = cosf(st->tilt), sx = sinf(st->tilt);
    const float scale = st->fill * (float)(cv.w < cv.h ? cv.w : cv.h) * 0.5f;
    for (int i = 0; i < n; i++) {
        vtx* q = &v[i];
        const nj_vec3 p = q->p, m = q->n;
        float len = sqrtf(m.x * m.x + m.y * m.y + m.z * m.z);
        len = len < 1e-9f ? 0.0f : (volume < 0.0f ? -1.0f : 1.0f) / len;
        const float pz = -sy * p.x + cy * p.z, nz = (-sy * m.x + cy * m.z) * len, ny = m.y * len;
        q->n.x = (cy * m.x + sy * m.z) * len;
        q->n.y = cx * ny - sx * nz;
        q->n.z = sx * ny + cx * nz;
        q->lit = q->n.y * 0.50266f + q->n.z * 0.86450f; /* from the front, a little from above */
        q->lit = q->lit < 0.0f ? 0.0f : q->lit;
        q->p.x = (cy * p.x + sy * p.z) * scale + (float)cv.w * 0.5f;
        q->p.y = -(cx * p.y - sx * pz) * scale + (float)cv.h * 0.5f;
        q->p.z = sx * p.y + cx * pz;
    }
    each_tri(obj, v, st->dark_poly, draw_tri, &cv);
    shrink(&cv, st, bits, cover);
    free(cv.px);
    free(v);
    return 0;
}
