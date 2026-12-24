/*
 * vmu_carousel: VMU art carousel rendering primitives. See vmu_carousel.h.
 */
#include <string.h>

#include "vmu_carousel.h"

#include <openmenu_vmu_gradient.h>   /* vmu_gradient[32][48] (unpacked) */
#include <openmenu_vmu_digits.h>     /* vmu_digit_big/small[10][pose][H] rows + _cov */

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

void
vmu_bg(uint8_t pix[H][W]) {
    memcpy(pix, vmu_gradient, (size_t)H * W);
}

void
vmu_unpack(uint8_t out[H][W], const uint8_t frame[192]) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int hx = W - 1 - x, hy = H - 1 - y;
            out[y][x] = (frame[hy * 6 + hx / 8] & (0x80 >> (hx % 8))) ? 1 : 0;
        }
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

/* Blit one outline digit into a content layer at (x0,y0). */
static void
digit_into(uint8_t bits[H][W], uint8_t cov[H][W], int digit, int wag, int x0, int y0, int big) {
    int dw = big ? VMU_DIGIT_BIG_W : VMU_DIGIT_SMALL_W;
    int dh = big ? VMU_DIGIT_BIG_H : VMU_DIGIT_SMALL_H;
    int f = vmu_digit_pose[wag % VMU_DIGIT_FRAMES];
    for (int yy = 0; yy < dh; yy++) {
        int py = y0 + yy;
        if (py < 0 || py >= H) continue;
        uint32_t row = big ? vmu_digit_big[digit][f][yy] : vmu_digit_small[digit][f][yy];
        uint32_t cv = big ? vmu_digit_big_cov[digit][f][yy] : vmu_digit_small_cov[digit][f][yy];
        for (int xx = 0; xx < dw; xx++) {
            int px = x0 + xx;
            if (px < 0 || px >= W || !((cv >> xx) & 1)) continue;
            cov[py][px] = 1;
            bits[py][px] = (row >> xx) & 1;
        }
    }
}

void
vmu_content_stat(uint8_t bits[H][W], uint8_t cov[H][W], const char* label, const char* number, int wag) {
    int n = (int)strlen(number);
    int big = (n <= 2);
    int dw = big ? VMU_DIGIT_BIG_W : VMU_DIGIT_SMALL_W;
    int dh = big ? VMU_DIGIT_BIG_H : VMU_DIGIT_SMALL_H;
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
        digit_into(bits, cov, c - '0', wag, ox + i * (dw + gap), oy, big);
    }
}
