/* globe: see globe.h. */
#include <math.h>
#include <string.h>

#include "gfx.h"
#include "globe.h"
#include "globe_data.inc"

#define TEXLIST 0x2F01 /* the picture is a gfx_dyn one under this number */
#define RAD (3.14159265f / 180.0f)
#define N_VERT ((int)(sizeof(globe_vertex) / sizeof(globe_vertex[0])))
#define N_FACE ((int)(sizeof(globe_face) / sizeof(globe_face[0])))

/* a little perspective: what is nearer is larger */
#define NEARER 0.12f
#define FIT 0.93f

typedef struct {
    float cx, cy, r, slat, clat, slon, clon;
} view_t;

static view_t
view(float cx, float cy, float r, float lat, float lon) {
    return (view_t){cx, cy, r, sinf(lat * RAD), cosf(lat * RAD), sinf(lon * RAD), cosf(lon * RAD)};
}

/* A point of the ball (x right, y up, z to the eye at 0, 0) on the screen; returns its z. */
static float
turned(const view_t* v, float x, float y, float z, float* px, float* py, float n[3]) {
    const float x1 = x * v->clon - z * v->slon, z1 = x * v->slon + z * v->clon;
    const float y2 = y * v->clat - z1 * v->slat, z2 = y * v->slat + z1 * v->clat, k = v->r * FIT / (1.0f - z2 * NEARER);
    *px = v->cx + x1 * k;
    *py = v->cy - y2 * k;
    if (n) {
        n[0] = x1, n[1] = y2, n[2] = z2;
    }
    return z2;
}

void
globe_draw(const bscene_sink* sink, float cx, float cy, float r, float lat, float lon, float z, float light) {
    static int picture = -1;
    static float px[N_VERT], py[N_VERT], n[N_VERT][3];
    const bscene_texref tex = {BSCENE_TEX_TEXLIST, TEXLIST, 0, 0};
    if (picture < 0 || !gfx_dyn_valid(picture)) {
        picture = gfx_dyn_create_vq565(globe_book, globe_index, 512, 512);
        gfx_decal_override(TEXLIST, picture);
    }
    const view_t v = view(cx, cy, r, lat, lon);
    for (int i = 0; i < N_VERT; i++) {
        turned(&v, (float)globe_vertex[i][0] * (1.0f / 16384.0f), (float)globe_vertex[i][1] * (1.0f / 16384.0f), (float)globe_vertex[i][2] * (1.0f / 16384.0f),
               &px[i], &py[i], n[i]);
    }
    for (int f = 0; f < N_FACE; f++) {
        const unsigned char* q = globe_face[f].v;
        if ((px[q[1]] - px[q[0]]) * (py[q[2]] - py[q[0]]) - (px[q[2]] - px[q[0]]) * (py[q[1]] - py[q[0]]) >= 0) {
            continue; /* on the other side */
        }
        /* one light for the whole face, from the upper left */
        float d = (n[q[0]][0] + n[q[1]][0] + n[q[2]][0]) * -0.151f + (n[q[0]][1] + n[q[1]][1] + n[q[2]][1]) * 0.184f + (n[q[0]][2] + n[q[1]][2] + n[q[2]][2]) * 0.235f;
        d = (0.42f + 0.68f * (d > 0 ? d : 0)) * (1.0f / 1.1f) * light;
        const uint32_t g = (uint32_t)((d > 1.0f ? 1.0f : d) * 255.0f), c = 0xFF000000u | g << 16 | g << 8 | g;
        bscene_vtx t[3];
        for (int i = 0; i < 3; i++) {
            t[i] = (bscene_vtx){px[q[i]], py[q[i]], z, (float)globe_face[f].uv[i][0] * (1.0f / 4096.0f), (float)globe_face[f].uv[i][1] * (1.0f / 4096.0f), c, 0};
        }
        sink->strip(sink->user, t, 3, tex);
    }
}

float
globe_point(float cx, float cy, float r, float to_lat, float to_lon, float lat, float lon, float* x, float* y) {
    const view_t v = view(cx, cy, r, to_lat, to_lon);
    const float c = cosf(lat * RAD);
    return turned(&v, c * sinf(lon * RAD), sinf(lat * RAD), c * cosf(lon * RAD), x, y, NULL);
}

void
globe_light(const bscene_sink* sink, float x, float y, float size, float z, uint32_t argb, uint32_t core) {
    static const float at[9][2] = {{1, 0}, {0.707f, 0.707f}, {0, 1}, {-0.707f, 0.707f}, {-1, 0}, {-0.707f, -0.707f}, {0, -1}, {0.707f, -0.707f}, {1, 0}};
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    bscene_vtx t[10];
    memset(t, 0, sizeof(t));
    for (int i = 0; i < 8; i += 2) { /* two of its eight parts as a strip around the middle */
        for (int k = 0; k < 3; k++) {
            t[k == 0 ? 0 : k == 1 ? 1 : 3] = (bscene_vtx){x + at[i + k][0] * size, y + at[i + k][1] * size, z, 0, 0, argb & 0x00FFFFFFu, 0};
        }
        t[2] = (bscene_vtx){x, y, z, 0, 0, argb, 0};
        sink->strip(sink->user, t, 4, none);
    }
    static const signed char order[8] = {0, 1, 7, 2, 6, 3, 5, 4};
    const float s = size * 0.24f;
    for (int i = 0; i < 8; i++) {
        t[i] = (bscene_vtx){x + at[order[i]][0] * s, y + at[order[i]][1] * s, z + 0.0002f, 0, 0, core, 0};
    }
    sink->strip(sink->user, t, 8, none);
}

/* ---- places ---- */

static unsigned
hash(const char* s) {
    unsigned h = 2166136261u;
    for (; *s; s++) {
        h = (h ^ (unsigned char)*s) * 16777619u;
    }
    return h;
}

int
globe_zone(const char* zone, float* lat, float* lon) {
    const unsigned h = hash(zone);
    int lo = 0, hi = (int)(sizeof(globe_zone_at) / sizeof(globe_zone_at[0])) - 1;
    while (zone[0] && lo <= hi) {
        const int m = (lo + hi) / 2;
        if (globe_zone_at[m].hash == h) {
            *lat = (float)globe_zone_at[m].lat * 0.01f, *lon = (float)globe_zone_at[m].lon * 0.01f;
            return 1;
        }
        if (globe_zone_at[m].hash < h) {
            lo = m + 1;
        } else {
            hi = m - 1;
        }
    }
    return 0;
}

int
globe_country(const char* code, float* lat, float* lon, const char** name) {
    const char a = (char)(code[0] & ~0x20), b = code[0] ? (char)(code[1] & ~0x20) : 0;
    for (int i = 0; i < (int)(sizeof(globe_country_at) / sizeof(globe_country_at[0])); i++) {
        if (globe_country_at[i].code[0] == a && globe_country_at[i].code[1] == b) {
            *lat = (float)globe_country_at[i].lat * 0.01f, *lon = (float)globe_country_at[i].lon * 0.01f;
            *name = globe_country_at[i].name;
            return 1;
        }
    }
    return 0;
}

void
globe_somewhere(const char* text, float* lat, float* lon) {
    const unsigned h = hash(text), i = (h ^ h >> 13) % (sizeof(globe_spot) / sizeof(globe_spot[0]));
    *lat = (float)globe_spot[i][0] * 1.5f, *lon = (float)globe_spot[i][1] * 1.5f;
}
