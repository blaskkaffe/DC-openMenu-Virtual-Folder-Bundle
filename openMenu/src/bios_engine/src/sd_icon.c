/* sd_icon: see sd_icon.h. The back of an SD card, simple and flat like the menu's models: the corner cut at the top left, a row of
 * gold contacts in their moulded channel along the top and the shorter one beside the cut, the read / write switch on the right edge. */
#include "sd_icon.h"

#define CARD_ARGB 0xFF1F2536u   /* blackish grey-blue */
#define SWITCH_ARGB 0xFF353C52u /* a little lighter */
#define RECESS_ARGB 0xFF0E1119u /* the moulded channel the contacts lie in: the gaps between them look like grooves */
#define RIM_ARGB 0xFF2E3650u    /* a lighter line along the top edge: the card's edge catching the light */
#define GOLD_TOP 0xFFFFE694u    /* the contacts: gold, lighter at the top end, as plated metal looks */
#define GOLD_MID 0xFFE8B430u
#define GOLD_LOW 0xFFB07E14u

#define CUT 6.0f    /* the cut corner (top left) */
#define ROUND 2.5f  /* the other three corners */

static void
tri(const bscene_sink* sink, float invw, uint32_t argb, float x0, float y0, float x1, float y1, float x2, float y2) {
    bscene_vtx v[3] = {{x0, y0, invw, 0.0f, 0.0f, argb, 0}, {x1, y1, invw, 0.0f, 0.0f, argb, 0}, {x2, y2, invw, 0.0f, 0.0f, argb, 0}};
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    sink->triangle(sink->user, v, none);
}

static void
quad(const bscene_sink* sink, float invw, uint32_t argb, float x, float y, float w, float h) {
    tri(sink, invw, argb, x, y, x + w, y, x, y + h);
    tri(sink, invw, argb, x + w, y, x + w, y + h, x, y + h);
}

/* A quad shaded from `top` to `bottom` (the PVR blends the vertex colours down it). */
static void
quad_v(const bscene_sink* sink, float invw, uint32_t top, uint32_t bottom, float x, float y, float w, float h) {
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    bscene_vtx a[3] = {{x, y, invw, 0.0f, 0.0f, top, 0}, {x + w, y, invw, 0.0f, 0.0f, top, 0}, {x, y + h, invw, 0.0f, 0.0f, bottom, 0}};
    bscene_vtx b[3] = {{x + w, y, invw, 0.0f, 0.0f, top, 0}, {x + w, y + h, invw, 0.0f, 0.0f, bottom, 0}, {x, y + h, invw, 0.0f, 0.0f, bottom, 0}};
    sink->triangle(sink->user, a, none);
    sink->triangle(sink->user, b, none);
}

static uint32_t
faded(uint32_t argb, float alpha) {
    return (argb & 0x00FFFFFFu) | ((uint32_t)((float)(argb >> 24) * alpha) << 24);
}

/* One contact: a plated pad, light at its top end and darker towards the bottom. */
static void
contact(const bscene_sink* sink, float invw, float alpha, float x, float y, float w, float h) {
    const float top = h * 0.35f;
    quad_v(sink, invw, faded(GOLD_TOP, alpha), faded(GOLD_MID, alpha), x, y, w, top);
    quad_v(sink, invw, faded(GOLD_MID, alpha), faded(GOLD_LOW, alpha), x, y + top, w, h - top);
}

void
sd_icon_draw(const bscene_sink* sink, float x, float y, float invw, float alpha) {
    if (!sink || !sink->triangle || alpha <= 0.0f) {
        return;
    }
    const float w = SD_ICON_W, h = SD_ICON_H;
    x = (float)(int)(x + 0.5f); /* on whole pixels, so the contacts and the grooves between them stay even wherever the card is */
    y = (float)(int)(y + 0.5f);
    const uint32_t card = faded(CARD_ARGB, alpha), sw = faded(SWITCH_ARGB, alpha), recess = faded(RECESS_ARGB, alpha),
                   rim = faded(RIM_ARGB, alpha);

    /* the card: a fan from its middle round the outline: the cut corner top left, the other three corners rounded (two points each) */
    const float r = ROUND, d = ROUND * 0.2929f; /* d: how far in a rounded corner's middle point is from the box corner */
    const float px[] = {x + CUT, x + w - r, x + w - d, x + w,     x + w,     x + w - d, x + w - r, x + r,     x + d,     x,         x};
    const float py[] = {y,       y,         y + d,     y + r,     y + h - r, y + h - d, y + h,     y + h,     y + h - d, y + h - r, y + CUT};
    const int n = (int)(sizeof(px) / sizeof(px[0]));
    float cx = x + w / 2.0f, cy = y + h / 2.0f;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        tri(sink, invw, card, cx, cy, px[i], py[i], px[j], py[j]);
    }
    /* the top edge catching the light, from the cut to the rounded corner */
    quad(sink, invw, rim, x + CUT, y, w - CUT - r, 1.0f);

    /* the read / write switch: a slider in a notch of the right edge */
    quad(sink, invw, recess, x + w - 3.0f, y + 14.0f, 3.0f, 9.0f);
    quad(sink, invw, sw, x + w - 3.0f, y + 15.0f, 2.0f, 4.0f);

    /* the contacts. As on a real card: a row of pads along the top edge in a moulded channel, with plastic ribs between them, the
     * last one (pin 8) narrower, and a shorter pad (pin 9) set lower beside the cut corner. Pads 2 px wide with a 1 px groove. */
    quad(sink, invw, recess, x + 5.0f, y + 1.0f, 17.0f, 10.0f); /* the channel: its dark shows as the grooves */
    for (int i = 0; i < 5; i++) {
        contact(sink, invw, alpha, x + 6.0f + 3.0f * (float)i, y + 1.0f, 2.0f, 9.0f);
    }
    contact(sink, invw, alpha, x + 21.0f, y + 1.0f, 1.0f, 9.0f); /* pin 8 */
    quad(sink, invw, recess, x + 1.0f, y + 7.0f, 4.0f, 8.0f);    /* pin 9, below the cut */
    contact(sink, invw, alpha, x + 2.0f, y + 8.0f, 2.0f, 6.0f);
}
