/*
 * vmu_carousel: VMU art carousel rendering primitives. See vmu_carousel.h.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <bios_lcd.h>
#include <bios_models.h>
#include <bios_scene.h>

#include "vmu_carousel.h"

#define W VMU_PX_W
#define H VMU_PX_H

/* 3x5 font, bit 2 is the left pixel. A..Z, 0..9, space, then . : - / ! ? ( ) */
static const uint8_t font3x5[][5] = {
    {0x7,0x5,0x7,0x5,0x5},{0x6,0x5,0x6,0x5,0x6},{0x7,0x4,0x4,0x4,0x7},{0x6,0x5,0x5,0x5,0x6},
    {0x7,0x4,0x6,0x4,0x7},{0x7,0x4,0x6,0x4,0x4},{0x7,0x4,0x5,0x5,0x7},{0x5,0x5,0x7,0x5,0x5},
    {0x7,0x2,0x2,0x2,0x7},{0x1,0x1,0x1,0x5,0x7},{0x5,0x5,0x6,0x5,0x5},{0x4,0x4,0x4,0x4,0x7},
    {0x5,0x7,0x7,0x5,0x5},{0x6,0x5,0x5,0x5,0x5},{0x7,0x5,0x5,0x5,0x7},{0x7,0x5,0x7,0x4,0x4},
    {0x7,0x5,0x5,0x7,0x1},{0x6,0x5,0x6,0x5,0x5},{0x7,0x4,0x7,0x1,0x7},{0x7,0x2,0x2,0x2,0x2},
    {0x5,0x5,0x5,0x5,0x7},{0x5,0x5,0x5,0x5,0x2},{0x5,0x5,0x7,0x7,0x5},{0x5,0x5,0x2,0x5,0x5},
    {0x5,0x5,0x2,0x2,0x2},{0x7,0x1,0x2,0x4,0x7},{0x7,0x5,0x5,0x5,0x7},{0x2,0x6,0x2,0x2,0x7},
    {0x7,0x1,0x7,0x4,0x7},{0x7,0x1,0x7,0x1,0x7},{0x5,0x5,0x7,0x1,0x1},{0x7,0x4,0x7,0x1,0x7},
    {0x7,0x4,0x7,0x5,0x7},{0x7,0x1,0x1,0x1,0x1},{0x7,0x5,0x7,0x5,0x7},{0x7,0x5,0x7,0x1,0x7},
    {0x0,0x0,0x0,0x0,0x0},{0x0,0x0,0x0,0x0,0x2},{0x0,0x2,0x0,0x2,0x0},{0x0,0x0,0x7,0x0,0x0},
    {0x1,0x1,0x2,0x4,0x4},{0x2,0x2,0x2,0x0,0x2},{0x7,0x1,0x3,0x0,0x2},{0x2,0x4,0x4,0x4,0x2},
    {0x2,0x1,0x1,0x1,0x2},
};

static int
glyph_index(char c) {
    static const char extra[] = " .:-/!?()";
    const char* e;
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= '0' && c <= '9') return 26 + (c - '0');
    e = strchr(extra, c);
    return e ? 36 + (int)(e - extra) : 36;
}

/* Draw text into a content layer: set bits=1 and cov=1 at each glyph pixel. */
static void
text_into(uint8_t bits[H][W], uint8_t cov[H][W], int x, int y, const char* s) {
    for (; *s; s++, x += 4) {
        const uint8_t* g = font3x5[glyph_index(*s)];
        for (int gy = 0; gy < 5; gy++)
            for (int gx = 0; gx < 3; gx++)
                if ((g[gy] >> (2 - gx)) & 1) {
                    int px = x + gx, py = y + gy;
                    if (px >= 0 && px < W && py >= 0 && py < H) { bits[py][px] = 1; cov[py][px] = 1; }
                }
    }
}

static int text_w(const char* s) { return (int)strlen(s) * 4 - 1; }

/* The backdrop: dots that get denser downwards, as the BIOS background gets darker */
void
vmu_bg(uint8_t pix[H][W]) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) pix[y][x] = (uint8_t)blcd_dither(x, y, 0.00925f * (float)y - 0.002f);
}

void
vmu_pack(uint8_t frame[192], const uint8_t pix[H][W]) {
    memset(frame, 0, 192);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (pix[y][x]) {
                int hx = W - 1 - x, hy = H - 1 - y;
                frame[hy * 6 + hx / 8] |= (uint8_t)(0x80 >> (hx % 8));
            }
}

/* ---- the models ---- */

/* The wag: 12 frames there and back, which pass most angles twice */
#define WAG_FRAMES 12
#define WAG_POSES  7
static const uint8_t wag_pose[WAG_FRAMES] = {0, 1, 2, 3, 2, 1, 0, 4, 5, 6, 5, 4};
static const uint8_t pose_frame[WAG_POSES] = {0, 1, 2, 3, 7, 8, 9};
#define WAG_ANGLE 0.27925f /* 16 degrees each way */

typedef struct {
    uint64_t bits[H], cov[H];
} sprite_t;

/* What was drawn is kept: a picture is drawn when it is needed for the first time. An icon takes 7 x 512 bytes, a digit the same. */
typedef struct {
    uint16_t model;
    uint8_t w, h;
    sprite_t* pose[WAG_POSES];
} set_t;
#define SETS (5 + 2 * 10)
static set_t sets[SETS];
static const bios_rom* model_rom;

void
vmu_models_init(const bios_rom* rom) {
    model_rom = rom;
}

static int globe_region = 1;

void
vmu_globe_region(int region) {
    globe_region = region;
}

/* Land as the picture has it: Japan is wider than it is, or nothing of it would be left at this size (a dot is more than 4 degrees). */
static int
earth_land(float lon, float lat) {
    static const float japan[][2] = {{130, 30}, {134, 31}, {140, 33}, {144, 36}, {145, 40}, {149, 43}, {146, 46}, {141, 44}, {140, 39.5f}, {136, 37}, {131, 35.5f}};
    enum { N = sizeof(japan) / sizeof(japan[0]) };
    if (lon > 128.0f && lon < 150.0f && lat > 29.0f && lat < 47.0f) {
        int in = 0;
        for (int k = 0, j = N - 1; k < N; j = k++) {
            if ((japan[k][1] > lat) != (japan[j][1] > lat)
                && lon < (japan[j][0] - japan[k][0]) * (lat - japan[k][1]) / (japan[j][1] - japan[k][1]) + japan[k][0]) {
                in = !in;
            }
        }
        if (in) return 1;
        if (lon > 131.0f && lat < 44.0f) return 0; /* the sea around it, and the real one's coast */
    }
    return bmodel_earth(lon, lat) == 1;
}

/* The earth, dot by dot from the coasts: the globe's own 320 triangles show no Europe at this size. Land is dark, the sea has shade below. */
#define GLOBE_SS 3
static int
draw_globe(float yaw, sprite_t* s) {
    static const float at[3][2] = {{130, 32}, {-95, 35}, {28, 28}}; /* by region: longitude, latitude of the middle */
    static uint8_t land[H][W], cover[H][W]; /* one thread only */
    const float* mid = at[globe_region == 0 ? 0 : globe_region == 2 ? 2 : 1];
    const float deg = 57.29578f, r = 14.9f, sn = sinf(mid[1] / deg), cs = cosf(mid[1] / deg);
    memset(land, 0, sizeof(land));
    memset(cover, 0, sizeof(cover));
    for (int j = 0; j < H * GLOBE_SS; j++) {
        for (int i = 0; i < W * GLOBE_SS; i++) {
            const float x = (((float)i + 0.5f) / GLOBE_SS - W / 2) / r, y = -(((float)j + 0.5f) / GLOBE_SS - H / 2) / r, q = 1.0f - x * x - y * y;
            if (q < 0.0f) continue;
            const float z = sqrtf(q);
            float lon = mid[0] + (atan2f(x, z * cs - y * sn) - yaw) * deg;
            if (lon > 180.0f) lon -= 360.0f;
            if (lon < -180.0f) lon += 360.0f;
            cover[j / GLOBE_SS][i / GLOBE_SS]++;
            land[j / GLOBE_SS][i / GLOBE_SS] += (uint8_t)earth_land(lon, asinf(y * cs + z * sn) * deg);
        }
    }
    memset(s, 0, sizeof(*s));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            if (cover[y][x] >= GLOBE_SS * GLOBE_SS / 2) s->cov[y] |= 1ull << x;
        }
    }
    for (int y = 0; y < H; y++) {
        const uint64_t c = s->cov[y], up = y ? s->cov[y - 1] : 0, down = y < H - 1 ? s->cov[y + 1] : 0;
        s->bits[y] = c & ~(up & down & (c << 1) & (c >> 1)); /* the edge */
        for (int x = 0; x < W; x++) {
            const float dx = ((float)x + 0.5f - W / 2) / r, dy = -((float)y + 0.5f - H / 2) / r, q = 1.0f - dx * dx - dy * dy;
            const float lit = 0.5f * dy + 0.75f * sqrtf(q > 0.0f ? q : 0.0f);
            if ((c >> x & 1) && (land[y][x] > GLOBE_SS * GLOBE_SS / 2 || blcd_dither(x, y, lit < 0.35f ? 0.35f : lit < 0.55f ? 0.12f : 0.0f))) {
                s->bits[y] |= 1ull << x;
            }
        }
    }
    return 0;
}

static int
draw_model(int model, int w, int h, float yaw, sprite_t* s) {
    if (model == BMODEL_GLOBE && w == W) return draw_globe(yaw, s);
    blcd_style st = {w, h, yaw, 0.16f, 0.82f, 0, -1};
    nj_object obj;
    uint32_t addr;

    if (w != W) { /* a digit */
        st.tilt = 0.14f;
        st.fill = 0.95f;
        st.outline = 1;
    }
    if (model >= BMODEL_BASE) {
        if (bmodel_build(model, &obj) != 0) return -1;
    } else {
        addr = model_rom ? bios_model_addr(model_rom, model) : 0;
        if (!addr || nj_object_load(model_rom, addr, &obj) != 0) return -1;
    }
    int rc = blcd_draw(&obj, &st, s->bits, s->cov);
    nj_object_free(&obj);
    return rc;
}

/* The picture of a model for a frame of the wag, NULL if it cannot be had */
static const sprite_t*
sprite(int model, int w, int h, int wag) {
    const int p = wag_pose[wag % WAG_FRAMES];
    set_t* set = NULL;
    for (int i = 0; i < SETS && !set; i++) {
        if (!sets[i].w) { /* the first free one */
            sets[i].model = (uint16_t)model;
            sets[i].w = (uint8_t)w;
            sets[i].h = (uint8_t)h;
        }
        if (sets[i].model == model && sets[i].w == w) set = &sets[i];
    }
    if (!set) return NULL;
    if (!set->pose[p]) {
        sprite_t* s = calloc(1, sizeof(*s));
        if (!s) return NULL;
        /* a model that cannot be drawn stays as an empty picture and is not tried again */
        if (draw_model(model, w, h, WAG_ANGLE * sinf(6.2831853f * (float)pose_frame[p] / WAG_FRAMES), s) != 0) memset(s, 0, sizeof(*s));
        set->pose[p] = s;
    }
    return set->pose[p];
}

/* Blit a picture into a content layer at (x0,y0). */
static void
blit(uint8_t bits[H][W], uint8_t cov[H][W], const sprite_t* s, int w, int h, int x0, int y0) {
    for (int y = 0; s && y < h; y++) {
        for (int x = 0; x < w; x++) {
            const int px = x0 + x, py = y0 + y;
            if (px < 0 || px >= W || py < 0 || py >= H || !((s->cov[y] >> x) & 1)) continue;
            cov[py][px] = 1;
            bits[py][px] = (s->bits[y] >> x) & 1;
        }
    }
}

void
vmu_content_model(uint8_t bits[H][W], uint8_t cov[H][W], int model, int wag) {
    memset(bits, 0, (size_t)H * W);
    memset(cov, 0, (size_t)H * W);
    if (model) blit(bits, cov, sprite(model, W, H, wag), W, H, 0, 0);
}

static int
covered(const uint8_t cov[H][W], int y, int x) {
    return (y >= 0 && y < H && x >= 0 && x < W && cov[y][x]);
}

void
vmu_place(uint8_t pix[H][W], const uint8_t bits[H][W], const uint8_t cov[H][W], int xoff) {
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int sx = x - xoff;                       /* source column in the content */
            if (sx < 0 || sx >= W) continue;
            if (cov[y][sx]) {
                pix[y][x] = bits[y][sx];             /* occlude the gradient */
            } else if (covered(cov, y, sx - 1) || covered(cov, y, sx + 1) ||
                       covered(cov, y - 1, sx) || covered(cov, y + 1, sx)) {
                pix[y][x] = 0;                        /* 1px white halo */
            }
        }
    }
}

#define DIGIT_BIG_W 22
#define DIGIT_BIG_H 30
#define DIGIT_SMALL_W 14
#define DIGIT_SMALL_H 26
#define MODEL_DIGIT 21 /* the ROM's 0, the others follow */

void
vmu_content_stat(uint8_t bits[H][W], uint8_t cov[H][W], const char* label, const char* number, int wag) {
    int n = (int)strlen(number);
    int big = (n <= 2);
    int dw = big ? DIGIT_BIG_W : DIGIT_SMALL_W;
    int dh = big ? DIGIT_BIG_H : DIGIT_SMALL_H;
    int gap = 2;

    memset(bits, 0, (size_t)H * W);
    memset(cov, 0, (size_t)H * W);
    text_into(bits, cov, (W - text_w(label)) / 2, 0, label);

    int total = n * dw + (n - 1) * gap;
    int ox = (W - total) / 2;
    int oy = 6;
    if (oy + dh > H) oy = H - dh;
    for (int i = 0; i < n; i++) {
        char c = number[i];
        if (c < '0' || c > '9') continue;
        blit(bits, cov, sprite(MODEL_DIGIT + c - '0', dw, dh, wag), dw, dh, ox + i * (dw + gap), oy);
    }
}
