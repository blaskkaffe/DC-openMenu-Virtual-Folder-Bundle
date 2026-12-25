#include "bg_palette.h"

#include <math.h>

/* The colours are the BIOS's own with another hue: a colour keeps its saturation (times `strong`) and its luminance (as the eye and WCAG's
 * contrast formula weigh it), so whatever stands on the background, and the waves in it, has the contrast it has on the BIOS blue. The hue is
 * given as the pure colour, 0..1 a channel. */
static const struct {
    const char* name;
    float r, g, b;
    float strong;
} palette[BG_PALETTE_COUNT] = {
    {"BIOS blue", 0, 0, 0, 0},
    {"Green", 0.0f, 1.0f, 0.30f, 1.0f},
    {"Orange", 1.0f, 0.42f, 0.0f, 1.2f},
    {"Purple", 0.45f, 0.0f, 1.0f, 0.85f},
    {"Red", 1.0f, 0.0f, 0.08f, 1.0f},
    {"Grey", 1.0f, 1.0f, 1.0f, 0.0f},
};

const char*
bg_palette_name(int index) {
    return index >= 0 && index < BG_PALETTE_COUNT ? palette[index].name : "?";
}

#define GAMMA 2.2f

static float
luminance(float r, float g, float b) {
    return 0.2126f * powf(r, GAMMA) + 0.7152f * powf(g, GAMMA) + 0.0722f * powf(b, GAMMA);
}

uint32_t
bg_palette_recolour(int index, uint32_t argb) {
    if (index <= 0 || index >= BG_PALETTE_COUNT) {
        return argb;
    }
    const float r = (float)((argb >> 16) & 0xFF) / 255.0f, g = (float)((argb >> 8) & 0xFF) / 255.0f, b = (float)(argb & 0xFF) / 255.0f;
    const float hi = r > g ? (r > b ? r : b) : (g > b ? g : b), lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
    if (hi <= 0.0f) {
        return argb;
    }
    const float light = luminance(r, g, b);
    float sat = (hi - lo) / hi * palette[index].strong, value;
    sat = sat > 1.0f ? 1.0f : sat;
    float cr, cg, cb;
    for (;;) { /* the hue at this saturation, as bright as needed; if full brightness is not enough, paler */
        cr = 1.0f - sat * (1.0f - palette[index].r), cg = 1.0f - sat * (1.0f - palette[index].g), cb = 1.0f - sat * (1.0f - palette[index].b);
        value = powf(light / luminance(cr, cg, cb), 1.0f / GAMMA);
        if (value <= 1.0f || sat <= 0.0f) {
            break;
        }
        sat = sat > 0.04f ? sat - 0.04f : 0.0f;
    }
    value = (value > 1.0f ? 1.0f : value) * 255.0f;
    return (argb & 0xFF000000u) | (uint32_t)(cr * value + 0.5f) << 16 | (uint32_t)(cg * value + 0.5f) << 8 | (uint32_t)(cb * value + 0.5f);
}

static uint32_t
dim(uint32_t argb) {
    uint32_t r = ((argb >> 16) & 0xFF) * 3 / 8, g = ((argb >> 8) & 0xFF) * 3 / 8, b = (argb & 0xFF) * 3 / 8;
    return 0xFF000000u | r << 16 | g << 8 | b;
}

void
bg_palette_apply(int index, int dark, uint32_t* top, uint32_t* bottom) {
    static int last_index = -1; /* asked every frame, and the same nearly always */
    static uint32_t from[2], to[2];
    if (index != last_index || *top != from[0] || *bottom != from[1]) {
        last_index = index;
        from[0] = *top, from[1] = *bottom;
        to[0] = bg_palette_recolour(index, *top), to[1] = bg_palette_recolour(index, *bottom);
    }
    *top = to[0];
    *bottom = to[1];
    if (dark) {
        *top = dim(*top);
        *bottom = dim(*bottom);
    }
}

uint32_t
bg_palette_wave_tint(int dark) {
    return dark ? 0x5F5F5Fu : 0xFFFFFFu; /* 255 * 3 / 8, as dim() */
}

uint32_t
bg_palette_bar_dark(void) {
    return 0xFF3C3C40u;
}
