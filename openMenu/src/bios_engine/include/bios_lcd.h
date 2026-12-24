/*
 * bios_lcd: draws a model (of the ROM, or one of bios_models.h) as a small black and white picture, for the VMU's 48x32 screen.
 * Software, no PVR. The look is the one of the owner's VMU art: an outline, dots on the side that is away from the light, light
 * dots along the inner edges.
 */
#ifndef BIOS_LCD_H
#define BIOS_LCD_H

#include <stdint.h>

#include "nj_model.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLCD_MAX_W 48
#define BLCD_MAX_H 32

typedef struct blcd_style {
    int w, h;        /* the picture, at most 48 x 32 */
    float yaw, tilt; /* radians */
    float fill;      /* size: 1 = as high as the picture */
    int outline;     /* only the outline of the shape (the numbers) */
    int dark_poly;   /* this material is drawn dark whatever the light (the land of the globe), -1 for none */
} blcd_style;

/* One row a word, bit x = column x. `bits`: the dark pixels, `cover`: the pixels the model covers. Takes about 220 KB and, on the console, 15 to 30 ms.
 * Returns 0, or -1 when there is nothing to draw or no memory. Has no state: any thread can call it. */
int blcd_draw(const nj_object* obj, const blcd_style* st, uint64_t bits[], uint64_t cover[]);

/* Is the pixel dark when `ink` (0..1) of the area is? An ordered 8x8 pattern: it does not swim when the picture moves. */
int blcd_dither(int x, int y, float ink);

#ifdef __cplusplus
}
#endif

#endif /* BIOS_LCD_H */
