/*
 * bios_models: procedural models in the style of the BIOS menu, see bios_models.h.
 * Flat shaded solids made of boxes, cylinders and a low poly sphere; the winding of every face is
 * fixed up against an outward direction, so the primitives only have to get the geometry right.
 */
#include "bios_models.h"

#include "bios_rom.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VERTS 4096
#define MAX_POLYS 64
#define MAX_TRIS 1600
#define PI_F 3.14159265f

#define STRIP_IGNORE_LIGHT 0x01
#define STRIP_IGNORE_SPECULAR 0x02
#define STRIP_DOUBLE_SIDED 0x10

typedef struct {
    int tex;
    uint32_t diffuse;
    uint8_t flags;
    int ntris;
    nj_corner* corners;
} bpoly;

typedef struct {
    nj_vertex* verts;
    int nverts;
    bpoly polys[MAX_POLYS];
    int npolys;
    int err;
} builder;

typedef nj_vec3 v3;

static v3
v3m(float x, float y, float z) {
    v3 r = {x, y, z};
    return r;
}
static v3
sub(v3 a, v3 b) {
    return v3m(a.x - b.x, a.y - b.y, a.z - b.z);
}
static v3
add(v3 a, v3 b) {
    return v3m(a.x + b.x, a.y + b.y, a.z + b.z);
}
static v3
mul(v3 a, float f) {
    return v3m(a.x * f, a.y * f, a.z * f);
}
static float
dot(v3 a, v3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
static v3
cross(v3 a, v3 b) {
    return v3m(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static v3
norm(v3 a) {
    float l = sqrtf(dot(a, a));
    return l > 1e-9f ? mul(a, 1.0f / l) : v3m(0, 0, 1);
}

static int
poly_new(builder* b, int tex, uint32_t diffuse, uint8_t flags) {
    if (b->npolys >= MAX_POLYS) {
        b->err = 1;
        return 0;
    }
    bpoly* p = &b->polys[b->npolys];
    p->tex = tex;
    p->diffuse = diffuse;
    p->flags = flags;
    p->ntris = 0;
    p->corners = (nj_corner*)calloc(3 * MAX_TRIS, sizeof(nj_corner));
    if (!p->corners) {
        b->err = 1;
    }
    return b->npolys++;
}

/* One triangle. `out` is a direction the face should look toward; nrm is NULL for a flat face. */
static void
tri(builder* b, int poly, const v3 p[3], const v3* nrm, const float uv[3][2], v3 out) {
    bpoly* bp = &b->polys[poly];
    if (b->err || !bp->corners || bp->ntris >= MAX_TRIS || b->nverts + 3 > MAX_VERTS) {
        b->err = 1;
        return;
    }
    int order[3] = {0, 1, 2};
    v3 n = cross(sub(p[1], p[0]), sub(p[2], p[0]));
    if (dot(n, n) < 1e-12f) {
        return; /* degenerate, e.g. at a pole */
    }
    if (dot(n, out) < 0.0f) {
        order[1] = 2;
        order[2] = 1;
        n = mul(n, -1.0f);
    }
    n = norm(n);
    for (int k = 0; k < 3; k++) {
        int s = order[k];
        nj_vertex* v = &b->verts[b->nverts];
        memset(v, 0, sizeof(*v));
        v->pos = p[s];
        v->nrm = nrm ? nrm[s] : n;
        v->valid = v->has_nrm = 1;
        nj_corner* c = &bp->corners[bp->ntris * 3 + k];
        c->idx = (uint16_t)b->nverts++;
        c->u = uv ? uv[s][0] : 0.0f;
        c->v = uv ? uv[s][1] : 0.0f;
    }
    bp->ntris++;
}

static void
quad(builder* b, int poly, v3 a, v3 bb, v3 c, v3 d, const float uv[4][2], v3 out) {
    v3 t0[3] = {a, bb, c}, t1[3] = {a, c, d};
    float u0[3][2], u1[3][2];
    if (uv) {
        memcpy(u0[0], uv[0], 8);
        memcpy(u0[1], uv[1], 8);
        memcpy(u0[2], uv[2], 8);
        memcpy(u1[0], uv[0], 8);
        memcpy(u1[1], uv[2], 8);
        memcpy(u1[2], uv[3], 8);
    }
    tri(b, poly, t0, NULL, uv ? u0 : NULL, out);
    tri(b, poly, t1, NULL, uv ? u1 : NULL, out);
}

/* Rectangular frustum standing on y: bottom half sizes (w0, d0) at y0, top (w1, d1) at y1, centred on (cx, cz). */
static void
frustum(builder* b, int poly, float cx, float cz, float y0, float y1, float w0, float d0, float w1, float d1, int bottom) {
    v3 bt[4] = {v3m(cx - w0, y0, cz - d0), v3m(cx + w0, y0, cz - d0), v3m(cx + w0, y0, cz + d0), v3m(cx - w0, y0, cz + d0)};
    v3 tp[4] = {v3m(cx - w1, y1, cz - d1), v3m(cx + w1, y1, cz - d1), v3m(cx + w1, y1, cz + d1), v3m(cx - w1, y1, cz + d1)};
    v3 mid = v3m(cx, (y0 + y1) / 2, cz);
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) & 3;
        v3 fc = mul(add(add(bt[i], bt[j]), add(tp[i], tp[j])), 0.25f);
        quad(b, poly, bt[i], bt[j], tp[j], tp[i], NULL, sub(fc, mid));
    }
    quad(b, poly, tp[0], tp[1], tp[2], tp[3], NULL, v3m(0, 1, 0));
    if (bottom) {
        quad(b, poly, bt[0], bt[1], bt[2], bt[3], NULL, v3m(0, -1, 0));
    }
}

#define CAP_BOTTOM 1
#define CAP_TOP 2

/* Cylinder (or cone frustum) from base centre `c` along `axis`; smooth radial normals on the side. */
static void
cylinder(builder* b, int side_poly, int cap_poly, int caps, int seg, v3 c, v3 axis, float r0, float r1, float len) {
    v3 a = norm(axis);
    v3 ref = fabsf(a.y) < 0.9f ? v3m(0, 1, 0) : v3m(1, 0, 0);
    v3 u = norm(cross(a, ref)), v = cross(a, u);
    v3 top = add(c, mul(a, len));
    for (int i = 0; i < seg; i++) {
        float t0 = 2 * PI_F * i / seg, t1 = 2 * PI_F * (i + 1) / seg;
        v3 d0 = add(mul(u, cosf(t0)), mul(v, sinf(t0))), d1 = add(mul(u, cosf(t1)), mul(v, sinf(t1)));
        v3 b0 = add(c, mul(d0, r0)), b1 = add(c, mul(d1, r0));
        v3 t0p = add(top, mul(d0, r1)), t1p = add(top, mul(d1, r1));
        v3 q1[3] = {b0, b1, t1p}, q2[3] = {b0, t1p, t0p};
        v3 n1[3] = {d0, d1, d1}, n2[3] = {d0, d1, d0};
        v3 out = add(d0, d1);
        tri(b, side_poly, q1, n1, NULL, out);
        tri(b, side_poly, q2, n2, NULL, out);
        if ((caps & CAP_TOP) && r1 > 0.0f) {
            v3 f[3] = {top, t0p, t1p};
            tri(b, cap_poly, f, NULL, NULL, a);
        }
        if ((caps & CAP_BOTTOM) && r0 > 0.0f) {
            v3 f[3] = {c, b0, b1};
            tri(b, cap_poly, f, NULL, NULL, mul(a, -1.0f));
        }
    }
}

/* Solid of revolution about the y axis through (cx, cy, cz): rings of (radius, height above cy), bottom to
 * top, z squeezed by zs. Normals point away from the inner point (cx, cy + inner_y, cz), which makes domes
 * look round. A cap closes the top (and the bottom if bottom_cap). */
static void
lathe(builder* b, int poly, int seg, const float (*ring)[2], int n, v3 c, float zs, float inner_y, int top_cap, int bottom_cap) {
    v3 in = v3m(c.x, c.y + inner_y, c.z);
    for (int i = 0; i + 1 < n; i++) {
        for (int k = 0; k < seg; k++) {
            float t0 = 2 * PI_F * k / seg, t1 = 2 * PI_F * (k + 1) / seg;
            v3 p[4] = {v3m(c.x + ring[i][0] * cosf(t0), c.y + ring[i][1], c.z + ring[i][0] * sinf(t0) * zs),
                       v3m(c.x + ring[i][0] * cosf(t1), c.y + ring[i][1], c.z + ring[i][0] * sinf(t1) * zs),
                       v3m(c.x + ring[i + 1][0] * cosf(t1), c.y + ring[i + 1][1], c.z + ring[i + 1][0] * sinf(t1) * zs),
                       v3m(c.x + ring[i + 1][0] * cosf(t0), c.y + ring[i + 1][1], c.z + ring[i + 1][0] * sinf(t0) * zs)};
            v3 nr[4];
            for (int q = 0; q < 4; q++) {
                nr[q] = norm(sub(p[q], in));
            }
            v3 out = add(nr[0], nr[2]);
            v3 t1v[3] = {p[0], p[1], p[2]}, t2v[3] = {p[0], p[2], p[3]};
            v3 n1[3] = {nr[0], nr[1], nr[2]}, n2[3] = {nr[0], nr[2], nr[3]};
            tri(b, poly, t1v, n1, NULL, out);
            tri(b, poly, t2v, n2, NULL, out);
        }
    }
    for (int cap = 0; cap < 2; cap++) {
        if ((cap == 0 && !top_cap) || (cap == 1 && !bottom_cap)) {
            continue;
        }
        int r = cap == 0 ? n - 1 : 0;
        float y = c.y + ring[r][1];
        for (int k = 0; k < seg; k++) {
            float t0 = 2 * PI_F * k / seg, t1 = 2 * PI_F * (k + 1) / seg;
            v3 f[3] = {v3m(c.x, y, c.z), v3m(c.x + ring[r][0] * cosf(t0), y, c.z + ring[r][0] * sinf(t0) * zs),
                       v3m(c.x + ring[r][0] * cosf(t1), y, c.z + ring[r][0] * sinf(t1) * zs)};
            tri(b, poly, f, NULL, NULL, v3m(0, cap == 0 ? 1.0f : -1.0f, 0));
        }
    }
}

/* Bent bar with a rectangular section (hy x hz half sizes) through `n` centres in the x-y plane. */
static void
bar(builder* b, int poly, const v3* c, int n, float hy, float hz) {
    v3 ring[8][4];
    for (int i = 0; i < n; i++) {
        v3 t = norm(sub(c[i + (i + 1 < n)], c[i - (i > 0)]));
        v3 nn = v3m(-t.y, t.x, 0.0f);
        ring[i][0] = add(add(c[i], mul(nn, hy)), v3m(0, 0, hz));
        ring[i][1] = add(add(c[i], mul(nn, -hy)), v3m(0, 0, hz));
        ring[i][2] = add(add(c[i], mul(nn, -hy)), v3m(0, 0, -hz));
        ring[i][3] = add(add(c[i], mul(nn, hy)), v3m(0, 0, -hz));
    }
    for (int i = 0; i + 1 < n; i++) {
        v3 mid = mul(add(c[i], c[i + 1]), 0.5f);
        for (int k = 0; k < 4; k++) {
            int j = (k + 1) & 3;
            v3 fc = mul(add(add(ring[i][k], ring[i][j]), add(ring[i + 1][k], ring[i + 1][j])), 0.25f);
            quad(b, poly, ring[i][k], ring[i][j], ring[i + 1][j], ring[i + 1][k], NULL, sub(fc, mid));
        }
    }
}

/* ---- finishing ----------------------------------------------------------------------------- */

static void
builder_free(builder* b) {
    for (int i = 0; i < b->npolys; i++) {
        free(b->polys[i].corners);
    }
    free(b->verts);
}

static int
builder_finish(builder* b, nj_object* out) {
    int ok = !b->err && b->nverts > 0;
    nj_node* node = ok ? (nj_node*)calloc(1, sizeof(nj_node)) : NULL;
    nj_mesh* mesh = node ? (nj_mesh*)calloc(1, sizeof(nj_mesh)) : NULL;
    if (mesh) {
        mesh->verts = (nj_vertex*)calloc((size_t)b->nverts, sizeof(nj_vertex));
        mesh->polys = (nj_poly*)calloc((size_t)b->npolys, sizeof(nj_poly));
    }
    if (!mesh || !mesh->verts || !mesh->polys) {
        if (mesh) {
            free(mesh->verts);
            free(mesh->polys);
        }
        free(mesh);
        free(node);
        builder_free(b);
        return -1;
    }
    memcpy(mesh->verts, b->verts, (size_t)b->nverts * sizeof(nj_vertex));
    mesh->nverts = b->nverts;
    for (int i = 0; i < b->npolys; i++) {
        const bpoly* s = &b->polys[i];
        nj_poly* d = &mesh->polys[mesh->npolys];
        if (s->ntris == 0) {
            continue;
        }
        d->tex = s->tex;
        d->diffuse = s->diffuse;
        d->has_diffuse = 1;
        d->has_uv = s->tex >= 0;
        d->strip_flags = s->flags;
        d->ntris = s->ntris;
        d->corners = (nj_corner*)malloc((size_t)s->ntris * 3 * sizeof(nj_corner));
        if (!d->corners) {
            continue; /* leaves the poly empty; drop it */
        }
        memcpy(d->corners, s->corners, (size_t)s->ntris * 3 * sizeof(nj_corner));
        mesh->npolys++;
    }
    node->scl.x = node->scl.y = node->scl.z = 1.0f;
    node->parent = -1;
    node->mesh = mesh;
    out->count = 1;
    out->nodes = node;
    builder_free(b);
    return 0;
}

static int
builder_start(builder* b) {
    memset(b, 0, sizeof(*b));
    b->verts = (nj_vertex*)calloc(MAX_VERTS, sizeof(nj_vertex));
    return b->verts ? 0 : -1;
}

/* ---- the models ---------------------------------------------------------------------------- */

static void
build_phone(builder* b) {
    int body = poly_new(b, -1, BMODEL_NOTE_COLOR, 0);
    int light = poly_new(b, -1, 0xFFB299FFu, 0);
    int white = poly_new(b, -1, 0xFFFFFFFFu, 0);
    int hub = poly_new(b, -1, 0xFFD2D2E6u, 0);

    /* square plinth, then the rounded, domed body of an old bakelite set */
    frustum(b, body, 0.0f, 0.0f, 0.0f, 0.8f, 4.3f, 3.5f, 4.0f, 3.2f, 0);
    static const float shell[4][2] = {{3.7f, 0.0f}, {3.6f, 0.9f}, {2.9f, 1.8f}, {1.6f, 2.4f}};
    lathe(b, body, 10, shell, 4, v3m(0.0f, 0.8f, 0.0f), 0.85f, 0.0f, 1, 0);
    /* the dial: one white disc with a small hub, on the sloped front */
    v3 tilt = norm(v3m(0.0f, cosf(0.85f), sinf(0.85f)));
    v3 centre = v3m(0.0f, 2.0f, 1.9f);
    cylinder(b, white, white, CAP_TOP, 12, centre, tilt, 1.75f, 1.75f, 0.3f);
    cylinder(b, hub, hub, CAP_TOP, 6, add(centre, mul(tilt, 0.3f)), tilt, 0.6f, 0.5f, 0.2f);
    /* handset: two round cups joined by an arched grip */
    static const float cup[3][2] = {{1.15f, 0.0f}, {1.3f, 0.8f}, {0.7f, 1.7f}};
    lathe(b, light, 7, cup, 3, v3m(-2.9f, 2.5f, 0.0f), 1.0f, -0.6f, 1, 0);
    lathe(b, light, 7, cup, 3, v3m(2.9f, 2.5f, 0.0f), 1.0f, -0.6f, 1, 0);
    const v3 grip[4] = {{-2.9f, 3.9f, 0.0f}, {-1.0f, 4.75f, 0.0f}, {1.0f, 4.75f, 0.0f}, {2.9f, 3.9f, 0.0f}};
    bar(b, light, grip, 4, 0.42f, 0.42f);
}

/* A winners' stand: three blocks in the Dreamcast's colours, the winner (light grey) in the middle, the second (orange) on its left and the third
 * (blue) on its right, about 8 units wide and 6 tall, centred on the origin. The numbers come later: bmodel_podium_digits. */
#define POD_BOTTOM (-3.2f)
#define POD_BACK (-1.4f) /* the backs line up: the deeper the block, the further it sticks out to the front */
/* The winner (1) is the widest and the deepest, the second (2) in between, the third (3) the smallest, the blocks touching: the 1 sticks
 * out a little to the front. */
static const float pod_h[3] = {6.0f, 4.2f, 3.0f};
static const float pod_w[3] = {3.2f, 2.8f, 2.4f};
static const float pod_d[3] = {2.8f, 2.4f, 2.0f};
static const float pod_cx[3] = {0.2f, -2.8f, 3.0f}; /* the 1 in the middle, the 2 to its left and the 3 to its right, 0.04 into each other */

#define POD_TAPER 0.95f /* the foot of a block is this much of its top's width and depth: the top is a tiny bit bigger */

static void
build_podium(builder* b) {
    static const uint32_t col[3] = {0xFFE4E6EEu, 0xFFE8681Cu, 0xFF1E5AB4u}; /* light grey (the winner), Dreamcast orange, Dreamcast blue */
    /* the faces are not depth sorted: the second (behind the winner) first, then the winner, then the third (its edge over the winner's) */
    static const int order[3] = {1, 0, 2};
    for (int k = 0; k < 3; k++) {
        const int i = order[k];
        int poly = poly_new(b, -1, col[i], 0);
        const float hw = pod_w[i] / 2.0f, hd = pod_d[i] / 2.0f, cz = POD_BACK + hd, fw = hw * POD_TAPER, fd = hd * POD_TAPER;
        const float y0 = POD_BOTTOM, y1 = POD_BOTTOM + pod_h[i], x = pod_cx[i];
        v3 b00 = v3m(x - fw, y0, cz - fd), b10 = v3m(x + fw, y0, cz - fd), b11 = v3m(x + fw, y0, cz + fd), b01 = v3m(x - fw, y0, cz + fd);
        v3 t00 = v3m(x - hw, y1, cz - hd), t10 = v3m(x + hw, y1, cz - hd), t11 = v3m(x + hw, y1, cz + hd), t01 = v3m(x - hw, y1, cz + hd);
        quad(b, poly, t00, t01, t11, t10, NULL, v3m(0, 1, 0));  /* top */
        quad(b, poly, b00, b10, b11, b01, NULL, v3m(0, -1, 0)); /* bottom */
        quad(b, poly, b01, b11, t11, t01, NULL, v3m(0, 0, 1));  /* front */
        quad(b, poly, b10, b00, t00, t10, NULL, v3m(0, 0, -1)); /* back */
        quad(b, poly, b11, b10, t10, t11, NULL, v3m(1, 0, 0));  /* right */
        quad(b, poly, b00, b01, t01, t00, NULL, v3m(-1, 0, 0)); /* left */
    }
}

/* A television of the console's time: a light grey cabinet that narrows to the back, a dark frame, a blue picture with a light corner, two
 * knobs and two feet. About 9 units wide and 8 tall, centred on the origin. The faces are in drawing order (they are not depth sorted). */
static void
build_tv(builder* b) {
    const int feet = poly_new(b, -1, 0xFF50525Au, 0), body = poly_new(b, -1, 0xFFC9CBD4u, 0), frame = poly_new(b, -1, 0xFF34363Eu, 0);
    const int glass = poly_new(b, -1, 0xFF2E6CC8u, 0), shine = poly_new(b, -1, 0xFF8CB8F0u, 0), knob = poly_new(b, -1, 0xFFE8681Cu, 0);
    const v3 front = v3m(0, 0, 1);
    for (int i = -1; i <= 1; i += 2) {
        const float x = 2.6f * (float)i;
        quad(b, feet, v3m(x - 0.7f, -4.1f, 1.0f), v3m(x + 0.7f, -4.1f, 1.0f), v3m(x + 0.7f, -3.2f, 1.0f), v3m(x - 0.7f, -3.2f, 1.0f), NULL, front);
    }
    const v3 f00 = v3m(-4.5f, -3.3f, 1.4f), f10 = v3m(4.5f, -3.3f, 1.4f), f11 = v3m(4.5f, 3.6f, 1.4f), f01 = v3m(-4.5f, 3.6f, 1.4f);
    const v3 b00 = v3m(-3.2f, -2.9f, -2.2f), b10 = v3m(3.2f, -2.9f, -2.2f), b11 = v3m(3.2f, 2.8f, -2.2f), b01 = v3m(-3.2f, 2.8f, -2.2f);
    quad(b, body, b01, f01, f11, b11, NULL, v3m(0, 1, 0));
    quad(b, body, f00, b00, b10, f10, NULL, v3m(0, -1, 0));
    quad(b, body, f10, b10, b11, f11, NULL, v3m(1, 0, 0));
    quad(b, body, b00, f00, f01, b01, NULL, v3m(-1, 0, 0));
    quad(b, body, f00, f10, f11, f01, NULL, front);
    quad(b, frame, v3m(-3.9f, -2.7f, 1.45f), v3m(2.7f, -2.7f, 1.45f), v3m(2.7f, 3.0f, 1.45f), v3m(-3.9f, 3.0f, 1.45f), NULL, front);
    quad(b, glass, v3m(-3.4f, -2.2f, 1.5f), v3m(2.2f, -2.2f, 1.5f), v3m(2.2f, 2.5f, 1.5f), v3m(-3.4f, 2.5f, 1.5f), NULL, front);
    quad(b, shine, v3m(-3.0f, 0.9f, 1.55f), v3m(-2.2f, 0.9f, 1.55f), v3m(-0.9f, 2.1f, 1.55f), v3m(-3.0f, 2.1f, 1.55f), NULL, front);
    quad(b, knob, v3m(3.1f, 1.8f, 1.5f), v3m(4.1f, 1.8f, 1.5f), v3m(4.1f, 2.8f, 1.5f), v3m(3.1f, 2.8f, 1.5f), NULL, front);
    quad(b, frame, v3m(3.1f, 0.2f, 1.5f), v3m(4.1f, 0.2f, 1.5f), v3m(4.1f, 1.2f, 1.5f), v3m(3.1f, 1.2f, 1.5f), NULL, front);
}

#define GLOBE_R 4.6f
#define GLOBE_FRONT_LON (-75.0f) /* the Americas face the viewer */
#define GLOBE_LEAN 0.35f           /* the north pole leans toward the viewer (radians) */
#ifndef GLOBE_SUBDIV
#define GLOBE_SUBDIV 2 /* 20 * 4^2 = 320 triangles; 3 gives 1280 */
#endif
#define GLOBE_MAX_FACES (20 << (2 * GLOBE_SUBDIV))

static v3
globe_orient(v3 p) {
    /* turn the earth so GLOBE_FRONT_LON faces +z, then lean the north pole toward the viewer */
    float a = -GLOBE_FRONT_LON * (PI_F / 180.0f);
    v3 q = v3m(p.x * cosf(a) + p.z * sinf(a), p.y, -p.x * sinf(a) + p.z * cosf(a));
    return v3m(q.x, q.y * cosf(GLOBE_LEAN) - q.z * sinf(GLOBE_LEAN), q.y * sinf(GLOBE_LEAN) + q.z * cosf(GLOBE_LEAN));
}

/* Continents and big islands as closed (lon, lat) loops in degrees. */
#define LOOP_END 999.0f
static const float globe_coast[][2] = {
    /* North America */
    {-168, 66}, {-162, 70}, {-156, 71.5}, {-141, 69.5}, {-128, 70}, {-115, 68}, {-95, 72}, {-85, 69}, {-82, 63}, {-93, 59}, {-94, 57}, {-80, 52}, {-79, 57}, {-77, 62}, {-70, 60}, {-62, 58}, {-56, 52}, {-60, 47}, {-66, 45}, {-70, 42}, {-74, 40}, {-76, 35}, {-81, 31}, {-80, 26}, {-82, 26}, {-84, 30}, {-90, 29.5}, {-94, 29}, {-97, 26}, {-97.5, 22}, {-95, 19}, {-91, 19}, {-90, 21}, {-87, 21}, {-88, 16}, {-84, 15}, {-83, 10}, {-79, 8.5}, {-83, 8}, {-86, 11}, {-92, 14.5}, {-96, 16}, {-105, 20}, {-109, 26}, {-114, 31}, {-117, 33}, {-121, 35}, {-124, 40}, {-124, 46}, {-125, 49}, {-130, 54}, {-135, 58}, {-140, 60}, {-148, 60}, {-152, 58}, {-158, 56}, {-163, 55}, {-158, 58}, {-162, 61}, {-165, 63}, {LOOP_END, 0},
    /* Greenland */
    {-73, 78}, {-60, 82}, {-30, 83}, {-20, 80}, {-18, 76}, {-22, 70}, {-32, 68}, {-43, 60}, {-48, 61}, {-53, 67}, {-56, 70}, {-67, 76}, {LOOP_END, 0},
    /* South America */
    {-77.5, 8.5}, {-72, 12}, {-65, 10.5}, {-60, 8}, {-52, 5}, {-50, 0}, {-44, -2}, {-35, -5}, {-35, -9}, {-39, -13}, {-39, -18}, {-41, -22}, {-48, -26}, {-53, -34}, {-58, -35}, {-57, -38}, {-62, -39}, {-65, -45}, {-68, -50}, {-69, -54}, {-72, -53}, {-75, -47}, {-73, -40}, {-71, -30}, {-70, -18}, {-76, -14}, {-81, -6}, {-80, -2}, {-78, 2}, {LOOP_END, 0},
    /* Africa */
    {-17, 21}, {-16, 28}, {-9, 32}, {-6, 36}, {10, 37}, {11, 33}, {20, 31}, {32, 31}, {34, 28}, {38, 20}, {43, 12}, {51, 11.5}, {48, 5}, {40, -3}, {40, -11}, {35, -20}, {33, -26}, {27, -34}, {20, -35}, {18, -30}, {12, -17}, {13, -8}, {9, -1}, {9, 4}, {5, 6}, {-2, 5}, {-8, 4.5}, {-13, 8}, {-17, 13}, {LOOP_END, 0},
    /* Eurasia */
    {-9, 37}, {-9, 43}, {-2, 44}, {-5, 48}, {2, 51}, {5, 53}, {8, 54}, {8, 57}, {10, 57}, {12, 54}, {21, 55}, {24, 59}, {30, 60}, {23, 60}, {22, 65}, {17, 61}, {19, 59}, {16, 56}, {12, 56}, {11, 59}, {5, 59}, {5, 62}, {14, 67}, {25, 71}, {33, 70}, {41, 67}, {40, 64}, {45, 68}, {60, 69}, {70, 73}, {80, 73}, {100, 77}, {113, 74}, {130, 71}, {140, 72}, {160, 70}, {170, 70}, {180, 68}, {180, 65}, {178, 63}, {163, 60}, {156, 51}, {155, 58}, {142, 59}, {137, 54}, {141, 52}, {140, 48}, {135, 43}, {130, 42}, {129, 35}, {126, 35}, {125, 40}, {121, 40}, {122, 37}, {119, 35}, {122, 31}, {121, 28}, {115, 23}, {110, 21}, {108, 17}, {106, 10}, {105, 9}, {101, 13}, {100, 7}, {103, 1.5}, {100, 3}, {98, 10}, {98, 16}, {94, 16}, {92, 22}, {87, 21.5}, {80, 15}, {77, 8}, {73, 17}, {72, 21}, {67, 24.5}, {61, 25}, {57, 26}, {56, 27}, {51, 30}, {49, 30}, {51, 25}, {56, 24}, {59, 22}, {52, 16}, {44, 12.5}, {43, 15}, {39, 21}, {35, 28}, {35, 31}, {36, 36.5}, {27, 37}, {26, 40.5}, {23, 40}, {24, 37}, {21, 37}, {19, 42}, {13, 45}, {12, 44}, {18, 40}, {16, 38}, {12, 41}, {9, 44}, {3, 43}, {0, 39}, {-2, 37}, {-6, 36}, {LOOP_END, 0},
    /* Australia */
    {114, -22}, {122, -18}, {130, -12}, {137, -12}, {136, -16}, {141, -17}, {142, -11}, {146, -19}, {153, -26}, {151, -33}, {147, -38}, {141, -38}, {135, -35}, {131, -31}, {124, -33}, {115, -34}, {114, -28}, {LOOP_END, 0},
    /* UK */
    {-5, 50}, {1, 51}, {2, 53}, {-3, 56}, {-5, 58.5}, {-6, 56}, {-3, 54}, {-5, 52}, {LOOP_END, 0},
    /* Japan */
    {130, 31}, {136, 34}, {140, 36}, {142, 40}, {142, 44}, {140, 42}, {137, 37}, {131, 34}, {LOOP_END, 0},
    /* Madagascar */
    {44, -25}, {47, -25}, {50, -15}, {49, -12}, {44, -17}, {LOOP_END, 0},
    /* Borneo */
    {109, 1}, {117, 7}, {119, 5}, {116, -4}, {110, -3}, {LOOP_END, 0},
    /* Sumatra */
    {95, 5}, {106, -6}, {104, -6}, {98, 0}, {LOOP_END, 0},
    /* New Guinea */
    {131, -1}, {141, -3}, {150, -10}, {142, -9}, {138, -8}, {LOOP_END, 0},
    /* New Zealand */
    {172, -34}, {178, -38}, {175, -41}, {167, -46}, {172, -41}, {LOOP_END, 0},
    {LOOP_END, LOOP_END},
};

/* Land test on the coarse continent loops (lon, lat in degrees), plus ice at the poles. */
static int
globe_surface(float lon, float lat) {
    if (lat > 78.0f || lat < -70.0f) {
        return 2; /* ice */
    }
    int start = 0, inside = 0;
    for (int i = 0;; i++) {
        if (globe_coast[i][0] == LOOP_END) {
            if (globe_coast[i][1] == LOOP_END) {
                break;
            }
            int n = i - start, in = 0;
            for (int k = 0, j = n - 1; k < n; j = k++) {
                const float* pk = globe_coast[start + k];
                const float* pj = globe_coast[start + j];
                if (((pk[1] > lat) != (pj[1] > lat)) && (lon < (pj[0] - pk[0]) * (lat - pk[1]) / (pj[1] - pk[1]) + pk[0])) {
                    in = !in;
                }
            }
            inside |= in;
            start = i + 1;
        }
    }
    return inside ? 1 : 0;
}

int
bmodel_earth(float lon, float lat) {
    return globe_surface(lon, lat);
}

static void
build_globe(builder* b) {
    /* BIOS palette: the green of the menu icons, a deep blue, a light ice colour */
    int sea = poly_new(b, -1, 0xFF2A5FD8u, 0);
    int land = poly_new(b, -1, 0xFF1CB257u, 0);
    int ice = poly_new(b, -1, 0xFFEAF2FFu, 0);

    /* icosahedron, subdivided twice: a faceted ball */
    struct globe_work {
        v3 vert[12 + 2 * GLOBE_MAX_FACES]; /* corners of the ball, with the midpoints added by the subdivision */
        int face[GLOBE_MAX_FACES][3], nface[GLOBE_MAX_FACES][3];
    }* work = malloc(sizeof(*work)); /* not static: the menu and the VMU picture's thread may build it at the same time */
    if (!work) {
        b->err = 1;
        return;
    }
    v3* vert = work->vert;
    int(*face)[3] = work->face, (*nface)[3] = work->nface;
    int nv = 12, nf = 20;
    const float t = (1.0f + sqrtf(5.0f)) / 2.0f;
    {
        const float a = 1.0f, c = t;
        const float pts[12][3] = {{-a, c, 0}, {a, c, 0}, {-a, -c, 0}, {a, -c, 0}, {0, -a, c}, {0, a, c},
                                  {0, -a, -c}, {0, a, -c}, {c, 0, -a}, {c, 0, a}, {-c, 0, -a}, {-c, 0, a}};
        for (int i = 0; i < 12; i++) {
            vert[i] = norm(v3m(pts[i][0], pts[i][1], pts[i][2]));
        }
    }
    static const int f0[20][3] = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                                  {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    memcpy(face, f0, sizeof(f0));
    for (int level = 0; level < GLOBE_SUBDIV; level++) {
        int nn = 0;
        for (int f = 0; f < nf; f++) {
            int m[3];
            for (int k = 0; k < 3; k++) {
                v3 mid = norm(add(vert[face[f][k]], vert[face[f][(k + 1) % 3]]));
                int found = -1;
                for (int q = 12; q < nv; q++) {
                    if (fabsf(vert[q].x - mid.x) + fabsf(vert[q].y - mid.y) + fabsf(vert[q].z - mid.z) < 1e-5f) {
                        found = q;
                        break;
                    }
                }
                if (found < 0) {
                    vert[nv] = mid;
                    found = nv++;
                }
                m[k] = found;
            }
            int a = face[f][0], bb = face[f][1], c = face[f][2];
            int quads[4][3] = {{a, m[0], m[2]}, {m[0], bb, m[1]}, {m[2], m[1], c}, {m[0], m[1], m[2]}};
            for (int k = 0; k < 4; k++) {
                memcpy(nface[nn++], quads[k], sizeof(int) * 3);
            }
        }
        nf = nn;
        memcpy(face, nface, sizeof(int) * (size_t)nf * 3);
    }
    for (int f = 0; f < nf; f++) {
        v3 corner[3], c = v3m(0, 0, 0);
        for (int k = 0; k < 3; k++) {
            corner[k] = vert[face[f][k]];
            c = add(c, corner[k]);
        }
        c = norm(c);
        float lat = asinf(c.y) * (180.0f / PI_F), lon = atan2f(c.x, c.z) * (180.0f / PI_F); /* unit sphere, lon 0 toward +z */
        /* land when at least two of four sample points (the middle and three points toward the corners) are land */
        int kind = globe_surface(lon, lat), votes = kind == 1;
        if (kind != 2) {
            for (int k = 0; k < 3; k++) {
                v3 q = norm(add(mul(c, 0.5f), mul(corner[k], 0.5f)));
                float qlat = asinf(q.y) * (180.0f / PI_F), qlon = atan2f(q.x, q.z) * (180.0f / PI_F);
                votes += globe_surface(qlon, qlat) == 1;
            }
            kind = votes >= 2;
        }
        v3 p[3];
        for (int k = 0; k < 3; k++) {
            p[k] = add(v3m(0.0f, 5.0f, 0.0f), mul(globe_orient(corner[k]), GLOBE_R));
        }
        tri(b, kind == 1 ? land : (kind == 2 ? ice : sea), p, NULL, NULL, sub(p[0], v3m(0, 5.0f, 0)));
    }
    free(work);
}

/* ---- the CD cases ----
 * Each is one closed box with a single skin: the cover, the back, the spine labels and the hinge are parts of its faces, beside each other, never
 * on top of each other, and nothing is inside. From any side a pixel then has one face of the case on it, so there is nothing to sort: the PVR
 * sorts the pixels of the translucent list by depth, and layers a fraction of a millimetre apart (as these models had: tray, label, clear
 * shell) came out in the wrong order here and there. Faces share their corners, with no corner in the middle of another face's edge, so no
 * pixel is left open between them. Clear plastic is the colour it has over what is behind it, and lets a little of the background through.
 * In millimetres, 125 tall (BMODEL_CASE_HEIGHT), x to the right, y up, the cover faces +z. */
#define CASE_S (BMODEL_CASE_HEIGHT / 125.0f)
#define CASE_X 71.0f
#define CASE_Y 62.5f
#define RIB_MM 18.2f /* one repeat of the ribs' picture: 8 ribs of 2.3 mm (on the list a real, finer rib is less than a pixel: it flickered) */

/* A strip of an even number of corners in the plane facing `out`; corners in mm. */
static void
cstrip(builder* b, int poly, const v3* p, const float (*uv)[2], int n, v3 out) {
    const v3 nn = norm(out);
    const int swap = dot(cross(sub(p[1], p[0]), sub(p[2], p[0])), out) < 0.0f; /* so that every triangle goes on the strip of the one before */
    for (int t = 0; t + 2 < n; t++) {
        const int at[3] = {t + (t & 1), t + 1 - (t & 1), t + 2};
        v3 q[3];
        const v3 nr[3] = {nn, nn, nn};
        float w[3][2];
        for (int k = 0; k < 3; k++) {
            const int i = swap ? at[k] ^ 1 : at[k];
            q[k] = mul(p[i], CASE_S);
            if (uv) {
                w[k][0] = uv[i][0], w[k][1] = uv[i][1];
            }
        }
        tri(b, poly, q, nr, uv ? w : NULL, out);
    }
}

/* A flat face or a part of one with a picture in it: `o` its corners from the top left, clockwise as seen; the picture is in by `in` (left, top,
 * right, bottom), with the corners' `uv`, and the frame around it has the poly `rim`. */
static void
cface(builder* b, int pic, int rim, const v3 o[4], const float in[4], const float uv[4][2], v3 out) {
    const v3 right = norm(sub(o[1], o[0])), down = norm(sub(o[3], o[0]));
    const v3 i[4] = {add(add(o[0], mul(right, in[0])), mul(down, in[1])), add(add(o[1], mul(right, -in[2])), mul(down, in[1])),
                     add(add(o[2], mul(right, -in[2])), mul(down, -in[3])), add(add(o[3], mul(right, in[0])), mul(down, -in[3]))};
    const v3 ps[4] = {i[0], i[3], i[1], i[2]};
    const float us[4][2] = {{uv[0][0], uv[0][1]}, {uv[3][0], uv[3][1]}, {uv[1][0], uv[1][1]}, {uv[2][0], uv[2][1]}};
    cstrip(b, pic, ps, us, 4, out);
    const v3 ring[10] = {o[0], i[0], o[1], i[1], o[2], i[2], o[3], i[3], o[0], i[0]};
    cstrip(b, rim, ring, NULL, 10, out);
}

static void
cquad(builder* b, int poly, const v3 o[4], const float (*uv)[2], v3 out) {
    const v3 ps[4] = {o[0], o[3], o[1], o[2]};
    float us[4][2];
    if (uv) {
        for (int k = 0; k < 2; k++) {
            us[0][k] = uv[0][k], us[1][k] = uv[3][k], us[2][k] = uv[1][k], us[3][k] = uv[2][k];
        }
    }
    cstrip(b, poly, ps, uv ? (const float(*)[2])us : NULL, 4, out);
}

/* The top (y > 0) or the bottom between two chains of corners (x, z) with rising x, the front one and the back one; `ribs`: the depth, for
 * the ribs' picture, 0 without. */
static void
ccap(builder* b, int poly, const float (*f)[2], int nf, const float (*k)[2], int nk, float y, float ribs) {
    int i = 0, j = 0;
    const v3 up = v3m(0, y, 0), nr[3] = {norm(up), norm(up), norm(up)};
    while (i + 1 < nf || j + 1 < nk) {
        const int front = j + 1 >= nk || (i + 1 < nf && f[i + 1][0] <= k[j + 1][0]);
        const float* c[3] = {f[i], k[j], front ? f[i + 1] : k[j + 1]};
        v3 q[3];
        float uv[3][2];
        for (int n = 0; n < 3; n++) {
            q[n] = v3m(c[n][0] * CASE_S, y * CASE_S, c[n][1] * CASE_S);
            uv[n][0] = c[n][0] / RIB_MM;
            uv[n][1] = 0.5f + (ribs > 0.0f ? c[n][1] / (ribs - 1.6f) * 0.5f : 0.0f); /* 0.8 mm at each side are plain */
        }
        tri(b, poly, q, nr, ribs > 0.0f ? uv : NULL, up);
        front ? i++ : j++;
    }
}

/* Equal corners once: fewer to turn, and the triangles find each other for strips. */
static void
case_merge(builder* b) {
    int* to = (int*)malloc((size_t)(b->nverts > 0 ? b->nverts : 1) * sizeof(int));
    if (!to) {
        return;
    }
    int n = 0;
    for (int i = 0; i < b->nverts; i++) {
        const nj_vertex v = b->verts[i];
        int j = 0;
        while (j < n && (memcmp(&b->verts[j].pos, &v.pos, sizeof(v.pos)) || memcmp(&b->verts[j].nrm, &v.nrm, sizeof(v.nrm)))) {
            j++;
        }
        if (j == n) {
            b->verts[n++] = v;
        }
        to[i] = j;
    }
    for (int p = 0; p < b->npolys; p++) {
        for (int c = 0; c < b->polys[p].ntris * 3; c++) {
            b->polys[p].corners[c].idx = (uint16_t)to[b->polys[p].corners[c].idx];
        }
    }
    b->nverts = n;
    free(to);
}

static const float uv_full[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
static const float uv_spine[4][2] = {{1, 1}, {0, 1}, {0, 0}, {1, 0}}; /* the spine labels read upwards */

#define FLAT STRIP_IGNORE_LIGHT

/* the cover's, the back's and the spine labels' polys */
static void
case_labels(builder* b, int* front, int* back, int* spine) {
    *front = poly_new(b, BMODEL_TEX_FRONT, 0xFFD4D4D4u, FLAT);
    *back = poly_new(b, BMODEL_TEX_BACK, 0xFFEAEAEAu, FLAT);
    *spine = poly_new(b, BMODEL_TEX_SPINE, 0xFFB4B4B4u, FLAT);
}

/* The jewel cases of Japan and America, 10.4 mm deep: white or dark with a ribbed hinge side, or clear with the inner label's picture there. */
typedef struct {
    uint32_t top, bottom, front, right, back; /* the plastic, by side: the light is in the colours */
    uint32_t hinge, spine;                    /* the front beside the cover; round the spine label */
    int ribs;
} jewel_look;
static const jewel_look jewel_looks[4] = {
    {0xFFA3B1B9u, 0xFF687076u, 0xFF9DA9B2u, 0xFF687076u, 0xFF687076u, 0xFFC5C5C0u, 0xFFA8A8A4u, 1}, /* white */
    {0xFFA3B1B9u, 0xFF687076u, 0xFF9DA9B2u, 0xFF687076u, 0xFF687076u, 0xFF323234u, 0xFF232325u, 1}, /* dark */
    {0xD8E2E4E4u, 0xD8B2B8BCu, 0xD8D6DADCu, 0xD8BCC2C6u, 0xD8BCC2C6u, 0xFFEEEEEAu, 0xFFEEEEEAu, 0}, /* clear, white tray */
    {0xD84E5258u, 0xD82A2D31u, 0xD8404449u, 0xD8303438u, 0xD8303438u, 0xFF0E0E10u, 0xFF0E0E10u, 0}, /* clear, black tray */
};
#define JEWEL_Z 5.2f
#define JEWEL_COVER -56.5f /* the cover starts 14.5 mm in from the hinge edge, as on the real ones */

static void
build_jewel(builder* b, const jewel_look* k) {
    const float X = CASE_X, Y = CASE_Y, Z = JEWEL_Z, C = JEWEL_COVER;
    int front, back, spine;
    case_labels(b, &front, &back, &spine);
    if (k->spine == 0xFFEEEEEAu) { /* white paper beside the white inner label */
        b->polys[spine].diffuse = 0xFFEAEAEAu;
    }
    const int rim = poly_new(b, -1, k->front, FLAT), rear = poly_new(b, -1, k->back, FLAT), side = poly_new(b, -1, k->right, FLAT), edge = poly_new(b, -1, k->spine, FLAT);
    const int top = poly_new(b, k->ribs ? BMODEL_TEX_RIBS : -1, k->top, FLAT), bottom = poly_new(b, k->ribs ? BMODEL_TEX_RIBS : -1, k->bottom, FLAT);
    const v3 fo = v3m(0, 0, 1), bo = v3m(0, 0, -1), lo = v3m(-1, 0, 0), ro = v3m(1, 0, 0);
    /* the front: the hinge side, then the 120 mm cover in its rim */
    const v3 hq[4] = {{-X, Y, Z}, {C, Y, Z}, {C, -Y, Z}, {-X, -Y, Z}};
    if (k->ribs) {
        const int h = poly_new(b, BMODEL_TEX_RIBS, k->hinge, FLAT);
        const float u = Y / RIB_MM, v = 0.8f / (C + X - 1.6f) * 0.5f;
        const float uv[4][2] = {{u, 0.25f - v}, {u, 0.75f + v}, {-u, 0.75f + v}, {-u, 0.25f - v}};
        cquad(b, h, hq, uv, fo);
    } else {
        const int h = poly_new(b, BMODEL_TEX_PILL, 0xFFFFFFFFu, FLAT);
        static const float in[4] = {0.6f, 1.7f, 0.3f, 1.7f};
        cface(b, h, edge, hq, in, uv_full, fo);
    }
    const v3 cq[4] = {{C, Y, Z}, {X, Y, Z}, {X, -Y, Z}, {C, -Y, Z}};
    static const float cin[4] = {0.3f, 2.5f, 1.4f, 2.5f};
    cface(b, front, rim, cq, cin, uv_full, fo);
    const v3 bq[4] = {{X, Y, -Z}, {-X, Y, -Z}, {-X, -Y, -Z}, {X, -Y, -Z}};
    static const float bin[4] = {1.0f, 3.0f, 1.0f, 3.0f}; /* the back inlay is 119 mm tall */
    cface(b, back, rear, bq, bin, uv_full, bo);
    const v3 sq[4] = {{-X, Y, -Z}, {-X, Y, Z}, {-X, -Y, Z}, {-X, -Y, -Z}};
    static const float sin_[4] = {1.4f, 2.5f, 1.9f, 2.5f};
    cface(b, spine, edge, sq, sin_, uv_spine, lo);
    const v3 rq[4] = {{X, Y, Z}, {X, Y, -Z}, {X, -Y, -Z}, {X, -Y, Z}};
    cquad(b, side, rq, NULL, ro);
    const float cf[3][2] = {{-X, Z}, {C, Z}, {X, Z}}, cb[2][2] = {{-X, -Z}, {X, -Z}};
    ccap(b, top, cf, 3, cb, 2, Y, k->ribs ? 2 * Z : 0);
    ccap(b, bottom, cf, 3, cb, 2, -Y, k->ribs ? 2 * Z : 0);
}

/* The blue PAL case, 17 mm deep, round at its right edge and a little at the hinge. The hinge side has the bar with the pill and the word
 * (a picture on the case's own blue). Lit like the menu's icons. */
#define PAL_BLUE 0xFF2A4D9Cu  /* the solid parts; gfx.c's pill_texture has it as its ground */
#define PAL_CLEAR 0xF04E70B0u /* the clear shell with the blue tray behind it */
static void
build_pal(builder* b) {
    const float X = CASE_X, Y = CASE_Y, Z = 8.5f;
    int front, back, spine;
    case_labels(b, &front, &back, &spine);
    const int blue = poly_new(b, -1, PAL_BLUE, 0), clear = poly_new(b, -1, PAL_CLEAR, 0);
    const int bar = poly_new(b, BMODEL_TEX_PILL, 0xFFFFFFFFu, STRIP_IGNORE_SPECULAR);
    static const float f[8][2] = {{-71.0f, 7.0f}, {-69.5f, 8.5f}, {-66.0f, 8.5f}, {-58.0f, 8.5f}, {-53.0f, 8.5f}, {68.0f, 8.5f}, {70.1213f, 7.6213f}, {71.0f, 5.5f}};
    static const float k[4][2] = {{-71.0f, -8.5f}, {68.0f, -8.5f}, {70.1213f, -7.6213f}, {71.0f, -5.5f}};
    for (int i = 0; i < 7; i++) {
        const v3 q[4] = {{f[i][0], Y, f[i][1]}, {f[i + 1][0], Y, f[i + 1][1]}, {f[i + 1][0], -Y, f[i + 1][1]}, {f[i][0], -Y, f[i][1]}};
        const v3 out = v3m(f[i][1] - f[i + 1][1], 0, f[i + 1][0] - f[i][0]);
        if (i == 4) {
            static const float in[4] = {0.4f, 2.5f, 1.0f, 2.5f};
            cface(b, front, clear, q, in, uv_full, out);
        } else {
            cquad(b, i == 2 ? bar : i < 4 ? blue : clear, q, i == 2 ? uv_full : NULL, out);
        }
    }
    const v3 rq[4] = {{X, Y, 5.5f}, {X, Y, -5.5f}, {X, -Y, -5.5f}, {X, -Y, 5.5f}};
    cquad(b, clear, rq, NULL, v3m(1, 0, 0));
    for (int i = 0; i < 3; i++) { /* from the round edge to the back, seen from behind */
        const v3 q[4] = {{k[i + 1][0], Y, k[i + 1][1]}, {k[i][0], Y, k[i][1]}, {k[i][0], -Y, k[i][1]}, {k[i + 1][0], -Y, k[i + 1][1]}};
        const v3 out = v3m(k[i + 1][1] - k[i][1], 0, k[i][0] - k[i + 1][0]);
        if (i == 0) {
            static const float in[4] = {0.6f, 3.0f, 0.6f, 3.0f};
            cface(b, back, clear, q, in, uv_full, out);
        } else {
            cquad(b, clear, q, NULL, out);
        }
    }
    const v3 sq[4] = {{-X, Y, -Z}, {-X, Y, 7.0f}, {-X, -Y, 7.0f}, {-X, -Y, -Z}};
    static const float sin_[4] = {0.3f, 2.5f, 0.3f, 2.5f};
    cface(b, spine, blue, sq, sin_, uv_spine, v3m(-1, 0, 0));
    ccap(b, clear, f, 8, k, 4, Y, 0);
    ccap(b, clear, f, 8, k, 4, -Y, 0);
}

/* The double CD case (two to four discs, the "fat box"): 142 x 125 x 24 mm. Its top and bottom are dark grey and ribbed,
 * the cover and the back have the whole width (no hinge strip), and each side has two spine labels, one per half, with a dark gap between. */
static void
build_double_case(builder* b) {
    const float X = CASE_X, Y = CASE_Y, Z = 12.0f, G = 0.8f; /* half the depth, half the gap */
    int front, back, spine;
    case_labels(b, &front, &back, &spine);
    const int end = poly_new(b, BMODEL_TEX_RIBS, 0xFF55585Eu, 0);
    const int rim = poly_new(b, -1, 0xF05E6167u, FLAT), gap = poly_new(b, -1, 0xFF18191Bu, FLAT);
    const v3 fq[4] = {{-X, Y, Z}, {X, Y, Z}, {X, -Y, Z}, {-X, -Y, Z}}, bq[4] = {{X, Y, -Z}, {-X, Y, -Z}, {-X, -Y, -Z}, {X, -Y, -Z}};
    static const float fin[4] = {1.4f, 2.5f, 1.4f, 2.5f}, bin[4] = {1.4f, 3.0f, 1.4f, 3.0f};
    cface(b, front, rim, fq, fin, uv_full, v3m(0, 0, 1));
    cface(b, back, rim, bq, bin, uv_full, v3m(0, 0, -1));
    const float z[4] = {-Z, -G, G, Z};
    for (int s = -1; s <= 1; s += 2) {
        for (int i = 0; i < 3; i++) { /* from the left as seen: from the back on the left side, from the front on the right one */
            const float z0 = s < 0 ? z[i] : z[3 - i], z1 = s < 0 ? z[i + 1] : z[2 - i], x = X * (float)s;
            const v3 q[4] = {{x, Y, z0}, {x, Y, z1}, {x, -Y, z1}, {x, -Y, z0}}, out = v3m((float)s, 0, 0);
            if (i == 1) {
                cquad(b, gap, q, NULL, out);
            } else { /* labels of 10 mm (the spine pictures of the double kinds are made for that) */
                const float in[4] = {i ? 0.2f : 1.0f, 2.5f, i ? 1.0f : 0.2f, 2.5f};
                cface(b, spine, rim, q, in, uv_spine, out);
            }
        }
        const float y = Y * (float)s;
        v3 p[8];
        float uv[8][2];
        for (int i = 0; i < 8; i++) {
            p[i] = v3m(i & 1 ? X : -X, y, z[i >> 1]);
            uv[i][0] = p[i].x / RIB_MM, uv[i][1] = 0.5f + p[i].z / (2 * Z - 1.6f) * 0.5f;
        }
        cstrip(b, end, p, (const float(*)[2])uv, 8, v3m(0, (float)s, 0));
    }
}
#undef FLAT

/* The game list's case (BMODEL_LCASE_*): the full case without what the list never needs: the back cover's faces (the card tilts at
 * most 30 degrees, the back never shows) are left out, and the spine label is a flat colour, the kind's label colour, instead of
 * its picture. The rest (edges, ribs, hinge side, inner label) is the full case's, so the card looks the same. */
static void
list_case_from_full(builder* b, int single) {
    uint32_t spine;
    switch (single) {
        case BMODEL_CASE_PAL: spine = 0xFF2D52A7u; break;                                /* blue, its lighter patch */
        case BMODEL_CASE_DARK: case BMODEL_CASE_CLEAR_BLACK: spine = 0xFF101012u; break; /* the American black label */
        case BMODEL_CASE_CLEAR_WHITE: spine = 0xFFF4F4F0u; break;                       /* the American white label */
        default: spine = 0xFFF2F2EEu; break;                                            /* the Japanese white label */
    }
    for (int i = 0; i < b->npolys; i++) {
        bpoly* p = &b->polys[i];
        if (p->tex == BMODEL_TEX_BACK) {
            p->ntris = 0; /* left out by builder_finish */
        } else if (p->tex == BMODEL_TEX_SPINE) {
            p->tex = -1;
            p->diffuse = spine;
            p->flags |= STRIP_IGNORE_LIGHT;
        }
    }
}

static int
build_by_id(builder* b, int id) {
    switch (id) {
        case BMODEL_PHONE: build_phone(b); return 0;
        case BMODEL_GLOBE: build_globe(b); return 0;
        case BMODEL_PODIUM: build_podium(b); return 0;
        case BMODEL_TV: build_tv(b); return 0;
        case BMODEL_CASE_WHITE: build_jewel(b, &jewel_looks[0]); return 0;
        case BMODEL_CASE_DARK: build_jewel(b, &jewel_looks[1]); return 0;
        case BMODEL_CASE_CLEAR_WHITE: build_jewel(b, &jewel_looks[2]); return 0;
        case BMODEL_CASE_CLEAR_BLACK: build_jewel(b, &jewel_looks[3]); return 0;
        case BMODEL_CASE_PAL: build_pal(b); return 0;
        case BMODEL_CASE_WHITE_DOUBLE:
        case BMODEL_CASE_DARK_DOUBLE:
        case BMODEL_CASE_CLEAR_WHITE_DOUBLE:
        case BMODEL_CASE_CLEAR_BLACK_DOUBLE: build_double_case(b); return 0;
        default:
            if (bmodel_case_is_list(id)) {
                build_by_id(b, bmodel_case_full(id));
                list_case_from_full(b, bmodel_case_single(id));
                return 0;
            }
            return -1;
    }
}

/* ---- the devices for a controller port: tables made from the owner's models ---- */

typedef struct {
    int16_t x, y, z;
    int8_t nx, ny, nz;
} pad_vtx;
typedef struct {
    uint32_t diffuse, ambient;
    uint16_t ntris;
} pad_mat;
typedef struct {
    const pad_vtx* v;
    const uint16_t* i;
    const pad_mat* m;
    uint16_t nv, nm;
} pad_model;

#include "bios_pads.inc"

/* The size is built into the model and not left to the object's scale: the BIOS's light counts the scale (a model drawn smaller is darker), and
 * the devices are to have the controller's white. */
static float
pad_scale(int id) {
    /* The controller (6.5 units for its 155 mm) is the largest: no device is wider or reaches higher on the screen (77 x 71 pixels, the ports are
     * 100 apart), so that any two are clear of each other, also when one is selected and 1.2 times as large. The mouse has its real size.
     * What is in a card slot has 1.25, the memory card's size in these units. */
    static const float scale[BMODEL_ACC_MIC_BALL - BMODEL_PAD_MOUSE + 1] = {0.50f, 0.62f, 0.71f, 0.62f, 0.59f, 0.51f, 0.62f, 0.62f, 0.61f, 0.62f,
                                                                          1.25f, 1.25f, 1.25f};
    return id >= BMODEL_PAD_MOUSE && id <= BMODEL_ACC_MIC_BALL ? scale[id - BMODEL_PAD_MOUSE] : 1.0f;
}

float
bmodel_pad_lift(int id) {
    if (id < BMODEL_PAD_MOUSE || id > BMODEL_PAD_FLIGHT) {
        return 0.0f;
    }
    const pad_model* p = &pad_models[id - BMODEL_PAD_MOUSE];
    int low = 0;
    for (int i = 0; i < p->nv; i++) {
        low = p->v[i].y < low ? p->v[i].y : low;
    }
    const float y = (float)low * 0.001f * pad_scale(id);
    return y < -2.5f ? -2.5f - y : 0.0f; /* the controller is at -2.93, but only with its narrow grips */
}

static int
build_pad(const pad_model* p, float scale, float tall, const float off[3], nj_object* out) {
    const float unit = 0.001f * scale;
    nj_node* node = (nj_node*)calloc(1, sizeof(*node));
    nj_mesh* mesh = (nj_mesh*)calloc(1, sizeof(*mesh));
    nj_vertex* verts = (nj_vertex*)calloc(p->nv, sizeof(*verts));
    nj_poly* polys = (nj_poly*)calloc(p->nm, sizeof(*polys));
    out->count = 1;
    out->nodes = node;
    if (!node || !mesh || !verts || !polys) {
        free(polys);
        free(verts);
        free(mesh);
        nj_object_free(out);
        return -1;
    }
    node->parent = -1;
    node->scl = v3m(1.0f, 1.0f, 1.0f);
    node->mesh = mesh;
    mesh->nverts = p->nv;
    mesh->verts = verts;
    mesh->npolys = p->nm;
    mesh->polys = polys;
    for (int i = 0; i < p->nv; i++) {
        const pad_vtx* v = &p->v[i];
        verts[i].pos = v3m((float)v->x * unit + off[0], (float)v->y * unit * tall + off[1], (float)v->z * unit + off[2]);
        verts[i].nrm = norm(v3m(v->nx, v->ny, v->nz));
        verts[i].valid = verts[i].has_nrm = 1;
    }
    const uint16_t* at = p->i;
    for (int k = 0; k < p->nm; k++) {
        nj_poly* q = &polys[k];
        q->tex = -1;
        q->diffuse = p->m[k].diffuse;
        q->ambient = p->m[k].ambient;
        q->has_diffuse = q->has_ambient = 1;
        q->strip_flags = 0x0A; /* as the ROM's controller */
        q->corners = (nj_corner*)calloc(3u * p->m[k].ntris, sizeof(nj_corner));
        if (!q->corners) {
            nj_object_free(out);
            return -1;
        }
        q->ntris = p->m[k].ntris;
        for (int c = 0; c < 3 * q->ntris; c++) {
            q->corners[c].idx = *at++;
        }
    }
    return 0;
}

int
bmodel_build(int id, nj_object* out) {
    if (!out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (id >= BMODEL_PAD_MOUSE && id <= BMODEL_ACC_MIC_BALL) {
        /* What is in a card slot has its lower edge where a memory card has it (-5.27) and the BIOS's proportions: its card is 1.47 times as high as
         * wide, a real one (80 x 47 mm) 1.70, so it is 0.865 of its height. The rumble pack is then exactly as high as the card. */
#define SQUAT 0.865f
        static const struct { float off[3], tall; } fit[3] = {
            {{0.0f, 5.10f * 1.25f * SQUAT - 5.27f, 0.0f}, SQUAT}, {{0.0f, 4.97f * 1.25f * SQUAT - 5.27f, 0.0f}, SQUAT}, {{0.0f, -4.405f * 1.25f, -7.805f * 1.25f}, 1.0f}};
        static const float none[3] = {0.0f, 0.0f, 0.0f};
        const int k = id - BMODEL_ACC_MIC;
        return build_pad(&pad_models[id - BMODEL_PAD_MOUSE], pad_scale(id), k < 0 ? 1.0f : fit[k].tall, k < 0 ? none : fit[k].off, out);
    }
    builder b;
    if (builder_start(&b) != 0) {
        return -1;
    }
    if (build_by_id(&b, id) != 0) {
        builder_free(&b);
        return -1;
    }
    if (id != BMODEL_PHONE && id != BMODEL_GLOBE && id != BMODEL_PODIUM && id != BMODEL_TV) {
        case_merge(&b);
    }
    return builder_finish(&b, out);
}

/* The numbers sit on the blocks' fronts, shrunk to fit, in colours that stand out from the block under them. */
int
bmodel_podium_digits(const struct bios_rom* rom, nj_object* out) {
    static const int digit_model[3] = {22, 23, 24}; /* the CD player's 1, 2 and 3 (ROM models 21 + digit) */
    static const uint32_t digit_col[3] = {0xFF1E5AB4u, 0xFFFFFFFFu, 0xFFFFFFFFu};
    static const float digit_cx[3] = {-0.66f, 0.0f, 0.0f}; /* the 1 is off-centre in its model */
    const float s = 0.38f;
    if (!rom || !out || out->count != 1 || !out->nodes[0].mesh) {
        return -1;
    }
    nj_object d[3];
    for (int i = 0; i < 3; i++) {
        uint32_t addr = bios_model_addr(rom, digit_model[i]);
        if (!addr || nj_object_load(rom, addr, &d[i]) != 0 || d[i].count != 1 || !d[i].nodes[0].mesh) {
            for (int j = 0; j < i; j++) {
                nj_object_free(&d[j]);
            }
            if (addr && i >= 0 && d[i].nodes) {
                nj_object_free(&d[i]);
            }
            return -1;
        }
    }
    nj_node* nodes = (nj_node*)calloc(5, sizeof(nj_node));
    if (!nodes) {
        for (int i = 0; i < 3; i++) {
            nj_object_free(&d[i]);
        }
        return -1;
    }
    /* 0: the tilt (a little turned and leaning back, so the tops show), 1: the stand, 2..4: the numbers */
    nodes[0].scl.x = nodes[0].scl.y = nodes[0].scl.z = 1.0f;
    nodes[0].parent = -1;
    nodes[0].ang[0] = 0x08E4;  /* about 12 degrees: the tops lean toward the viewer */
    nodes[0].ang[1] = -0x038E; /* about -5 degrees: turned, so the side of the stand shows */
    nodes[1] = out->nodes[0];
    nodes[1].parent = 0;
    nodes[1].eval = 0;
    for (int i = 0; i < 3; i++) {
        nj_node n = d[i].nodes[0];
        for (int p = 0; p < n.mesh->npolys; p++) {
            n.mesh->polys[p].diffuse = digit_col[i];
            n.mesh->polys[p].has_diffuse = 1;
            n.mesh->polys[p].tex = -1;
            n.mesh->polys[p].has_uv = 0;
        }
        n.parent = 0;
        n.eval = 0; /* the ROM's own flags (a root's) would ignore the placement */
        n.ang[0] = n.ang[1] = n.ang[2] = 0;
        n.scl.x = n.scl.y = n.scl.z = s;
        n.pos.x = pod_cx[i] - digit_cx[i] * s;
        n.pos.y = POD_BOTTOM + pod_h[i] * 0.5f;
        n.pos.z = POD_BACK + pod_d[i] / 2.0f * (1.0f + (1.0f + POD_TAPER) / 2.0f) - 2.0f * s + 0.02f; /* the digit's back plane on the block's front face */
        nodes[2 + i] = n;
        free(d[i].nodes); /* the node's mesh now belongs to `nodes` */
    }
    free(out->nodes);
    out->nodes = nodes;
    out->count = 5;
    return 0;
}


/* The BACK marker (ROM model 0, node 0): the BIOS's own frame has corners cut differently (the picture's by one amount, the frame's by another),
 * which looks wonky. Here the frame and the picture are rebuilt with four identical rounded corners, same size, same depth, same texture. */
#define BK_SEG 6 /* segments per corner */
#define BK_N (4 * (BK_SEG + 1))
static void
bk_ring(float hx, float hy, float r, float z, float nz, float out_n, nj_vertex* v) {
    for (int k = 0; k < 4; k++) {
        const float cx = (k == 0 || k == 3) ? hx - r : -(hx - r), cy = (k == 0 || k == 1) ? hy - r : -(hy - r);
        for (int j = 0; j <= BK_SEG; j++) {
            const float a = ((float)k + (float)j / (float)BK_SEG) * 1.5707963f, c = cosf(a), sn = sinf(a);
            nj_vertex* q = &v[k * (BK_SEG + 1) + j];
            memset(q, 0, sizeof(*q));
            q->pos = v3m(cx + r * c, cy + r * sn, z);
            q->nrm = v3m(out_n * c, out_n * sn, nz);
            q->valid = q->has_nrm = 1;
        }
    }
}

int
bmodel_fix_back(nj_object* obj) {
    if (!obj || obj->count < 1 || !obj->nodes[0].mesh) {
        return -1;
    }
    nj_mesh* m = obj->nodes[0].mesh;
    if (m->npolys != 2 || m->polys[0].has_uv || !m->polys[1].has_uv || m->polys[1].ntris != 6) {
        return -1; /* not the ROM model this was made for */
    }
    const int nv = 5 * BK_N + 1; /* back, wall front, bevel outer, bevel inner, picture ring, picture centre */
    nj_vertex* verts = (nj_vertex*)calloc((size_t)nv, sizeof(nj_vertex));
    nj_corner* fr = (nj_corner*)calloc((size_t)BK_N * 4 * 3, sizeof(nj_corner)); /* wall + bevel: 2 quads per segment each */
    nj_corner* pic = (nj_corner*)calloc((size_t)BK_N * 3, sizeof(nj_corner));
    if (!verts || !fr || !pic) {
        free(verts);
        free(fr);
        free(pic);
        return -1;
    }
    const float OX = 2.60f, OY = 2.51f, OR = 0.62f, IX = 2.37f, IY = 2.30f, IR = 0.40f;
    bk_ring(OX, OY, OR, -0.36f, 0.0f, 1.0f, verts);
    bk_ring(OX, OY, OR, 0.04f, 0.0f, 1.0f, verts + BK_N);
    bk_ring(OX, OY, OR, 0.04f, 0.6f, 0.8f, verts + 2 * BK_N);
    bk_ring(IX, IY, IR, 0.21f, 0.6f, 0.8f, verts + 3 * BK_N);
    bk_ring(IX, IY, IR, 0.21f, 1.0f, 0.0f, verts + 4 * BK_N);
    nj_vertex* ctr = &verts[5 * BK_N];
    ctr->pos = v3m(0, 0, 0.21f);
    ctr->nrm = v3m(0, 0, 1);
    ctr->valid = ctr->has_nrm = 1;
    int nc = 0;
    for (int i = 0; i < BK_N; i++) {
        const int j = (i + 1) % BK_N;
        const int w[6] = {i, j, BK_N + j, i, BK_N + j, BK_N + i};
        for (int k = 0; k < 6; k++) {
            fr[nc].idx = (uint16_t)w[k];
            fr[nc++].u = 0;
        }
        const int b[6] = {2 * BK_N + i, 2 * BK_N + j, 3 * BK_N + i, 2 * BK_N + j, 3 * BK_N + j, 3 * BK_N + i};
        for (int k = 0; k < 6; k++) {
            fr[nc].idx = (uint16_t)b[k];
            fr[nc++].u = 0;
        }
    }
    int pc = 0;
    for (int i = 0; i < BK_N; i++) {
        const int j = (i + 1) % BK_N;
        const int t[3] = {5 * BK_N, 4 * BK_N + i, 4 * BK_N + j};
        for (int k = 0; k < 3; k++) {
            const nj_vertex* v = &verts[t[k]];
            pic[pc].idx = (uint16_t)t[k];
            pic[pc].u = (v->pos.x + IX) / (2.0f * IX) * 0.98f;
            pic[pc].v = (IY - v->pos.y) / (2.0f * IY) * 0.99f + 0.01f;
            pc++;
        }
    }
    free(m->verts);
    free(m->polys[0].corners);
    free(m->polys[1].corners);
    m->verts = verts;
    m->nverts = nv;
    m->polys[0].corners = fr;
    m->polys[0].ntris = nc / 3;
    m->polys[1].corners = pic;
    m->polys[1].ntris = pc / 3;
    return 0;
}
