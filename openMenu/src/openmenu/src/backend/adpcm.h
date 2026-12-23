/* adpcm: the sound chip's 4 bit samples (Yamaha ADPCM, low half of a byte first) back into 16 bit ones, for the visualizers. */
#pragma once

#include <stdint.h>

typedef struct adpcm {
    int value, step; /* {0, 127} at the start of a sound */
} adpcm;

static inline int
adpcm_next(adpcm* s, unsigned code) {
    static const int16_t scale[8] = {230, 230, 230, 230, 307, 409, 512, 614};
    const int d = (s->step * (int)(2 * (code & 7) + 1)) >> 3;
    s->value += code & 8 ? -d : d;
    s->value = s->value > 32767 ? 32767 : s->value < -32768 ? -32768 : s->value;
    s->step = (s->step * scale[code & 7]) >> 8;
    s->step = s->step < 127 ? 127 : s->step > 24576 ? 24576 : s->step;
    return s->value;
}
