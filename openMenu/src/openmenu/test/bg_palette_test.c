/* Host test: gcc -Isrc test/bg_palette_test.c src/bg_palette.c -lm */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "bg_palette.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static float
light(uint32_t c) {
    const float r = (float)((c >> 16) & 0xFF) / 255.0f, g = (float)((c >> 8) & 0xFF) / 255.0f, b = (float)(c & 0xFF) / 255.0f;
    return 0.2126f * powf(r, 2.2f) + 0.7152f * powf(g, 2.2f) + 0.0722f * powf(b, 2.2f);
}

static float
contrast(uint32_t a, uint32_t b) {
    return (light(a) + 0.05f) / (light(b) + 0.05f);
}

int
main(void) {
    uint32_t t = 0xFFB0D0D0u, b = 0xFF4060C0u;
    bg_palette_apply(0, 0, &t, &b);
    CHECK(t == 0xFFB0D0D0u && b == 0xFF4060C0u); /* the BIOS gradient is untouched */
    bg_palette_apply(0, 1, &t, &b);
    CHECK(t == 0xFF424E4Eu && b == 0xFF182448u);
    for (int i = 1; i < BG_PALETTE_COUNT; i++) { /* white text and dark text have the contrast they have on the BIOS blue */
        static const uint32_t blue[4] = {0xFFB0D0D0u, 0xFF4060C0u, 0xFF80A0E0u, 0xFFF0F8FFu};
        for (int k = 0; k < 4; k++) {
            const float was = contrast(0xFFFFFFFFu, blue[k]), now = contrast(0xFFFFFFFFu, bg_palette_recolour(i, blue[k]));
            CHECK(fabsf(now / was - 1.0f) < 0.02f);
        }
        CHECK(bg_palette_recolour(i, 0x40FFFFFFu) == 0x40FFFFFFu && bg_palette_recolour(i, 0x12000000u) == 0x12000000u);
    }
    t = 0xFFB0D0D0u; b = 0xFF4060C0u;
    bg_palette_apply(99, 0, &t, &b);
    CHECK(t == 0xFFB0D0D0u); /* out of range: ignored */
    CHECK(!strcmp(bg_palette_name(5), "Grey") && !strcmp(bg_palette_name(-1), "?"));
    for (int i = 0; i < BG_PALETTE_COUNT; i++) {
        t = 0xFFFFFFFFu; b = 0xFFFFFFFFu;
        bg_palette_apply(i, 1, &t, &b);
        CHECK((t >> 24) == 0xFF && (b & 0xFF) <= 0x60);
    }
    CHECK(bg_palette_wave_tint(0) == 0xFFFFFFu && bg_palette_wave_tint(1) == 0x5F5F5Fu); /* 255 * 3 / 8 */
    CHECK(bg_palette_bar_dark() >> 24 == 0xFF);
    printf(failures ? "%d failures\n" : "bg_palette ok\n", failures);
    return failures != 0;
}
