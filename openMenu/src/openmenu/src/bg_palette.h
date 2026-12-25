/* bg_palette: the background colour choice and dark mode of the Settings menu. Pure arithmetic, host-tested (test/bg_palette_test.c). */
#pragma once

#include <stdint.h>

#define BG_PALETTE_COUNT 6 /* 0 is the BIOS's own gradient, left untouched */
const char* bg_palette_name(int index);

/* An ARGB colour of the BIOS's blue background in the chosen hue: same luminance, same saturation, alpha kept. index 0 changes nothing. Used
 * for the gradient and for every pixel of the waves' picture (gfx_set_wave_recolour). */
uint32_t bg_palette_recolour(int index, uint32_t argb);
/* Apply the choice to the gradient the BIOS gives (ARGB, top and bottom). index 0 keeps the BIOS colours; dark dims either. */
void bg_palette_apply(int index, int dark, uint32_t* top, uint32_t* bottom);
/* The multiplier for the background's waves (bscene_set_background_tint): dimmed in dark mode, 0xFFFFFF else. */
uint32_t bg_palette_wave_tint(int dark);
/* The header bar's colour in dark mode (0xAARRGGBB). */
uint32_t bg_palette_bar_dark(void);
