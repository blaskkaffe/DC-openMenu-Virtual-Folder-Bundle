/* radio_vis: see radio_vis.h. */
#include <math.h>
#include <string.h>

#include "radio_vis.h"

#define PI 3.14159265f
#define MAX_BANDS 100
#define FFT_N (RV_SAMPLES / 2) /* complex: the real samples two by two */

/* ---- numbers ------------------------------------------------------------------------------------------------------------ */

static uint32_t seed = 0x9E3779B9u;
static float
rnd(void) { /* 0..1 */
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (float)(int)(seed & 0xFFFFu) * (1.0f / 65536.0f);
}

static float
clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

static float
turn(float a) { /* kept small, so that sinf stays exact and quick */
    return a > 2.0f * PI ? a - 2.0f * PI : a < -2.0f * PI ? a + 2.0f * PI : a;
}

static uint32_t
rgba(float r, float g, float b, float a) {
    return (uint32_t)(int)(clampf(a, 0, 1) * 255.0f) << 24 | (uint32_t)(int)(clampf(r, 0, 1) * 255.0f) << 16
           | (uint32_t)(int)(clampf(g, 0, 1) * 255.0f) << 8 | (uint32_t)(int)(clampf(b, 0, 1) * 255.0f);
}

/* hue 0..1 (goes round), saturation, brightness, alpha */
static uint32_t
hsv(float h, float s, float v, float a) {
    h -= (float)(int)h;
    h = (h < 0 ? h + 1.0f : h) * 6.0f;
    const int i = (int)h;
    const float f = h - (float)i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    switch (i) {
        case 0: return rgba(v, t, p, a);
        case 1: return rgba(q, v, p, a);
        case 2: return rgba(p, v, t, a);
        case 3: return rgba(p, q, v, a);
        case 4: return rgba(t, p, v, a);
        default: return rgba(v, p, q, a);
    }
}

static uint32_t
with_alpha(uint32_t c, float a) {
    return (c & 0x00FFFFFFu) | (uint32_t)(int)(clampf(a, 0, 1) * 255.0f) << 24;
}

static uint32_t
dimmed(uint32_t c, float k) {
    const uint32_t k256 = (uint32_t)(int)(k * 256.0f); /* two channels with one multiplication */
    return (c & 0xFF000000u) | ((c & 0x00FF00FFu) * k256 >> 8 & 0x00FF00FFu) | ((c & 0x0000FF00u) * k256 >> 8 & 0x0000FF00u);
}

/* ---- the music ---------------------------------------------------------------------------------------------------------- */

static struct {
    int n;               /* bands the running one asked for */
    float lv[MAX_BANDS]; /* 0..1: up at once, down slowly */
    float pk[MAX_BANDS]; /* marks that fall slower still */
    float soft[MAX_BANDS]; /* as lv with a softer rise and more weight on the loud ones */
    float loud, soft_loud; /* averages */
    float bass;          /* the low notes, 0..1 */
    float kick, kick_avg, kick_top; /* for the beats: below 150 Hz, not in dB, what it has been lately, and at most */
    int beat, beats;     /* a beat this frame; since the start */
    float since, glow;   /* seconds since the last one; 1 at a beat, falling to 0 */
    float top;           /* the loudest thing heard lately: the scale */
    float pcm[128];      /* the wave, -1..1 */
    float t, dt;
} mu;

/* the corners of a tube of n sides */
static void
round_table(float* c, float* s, int n) {
    for (int i = 0; i <= n; i++) {
        c[i] = cosf((float)(i % n) * (2.0f * PI / (float)n)), s[i] = sinf((float)(i % n) * (2.0f * PI / (float)n));
    }
}

static float win[RV_SAMPLES], tw_c[FFT_N], tw_s[FFT_N];
static uint16_t rev[FFT_N];
static float fr[FFT_N], fi[FFT_N], mag[FFT_N];
static int tables;

static void
make_tables(void) {
    for (int i = 0; i < RV_SAMPLES; i++) {
        win[i] = (0.5f - 0.5f * cosf(2.0f * PI * (float)i / RV_SAMPLES)) * (1.0f / 32768.0f) * (4.0f / RV_SAMPLES);
    }
    for (int i = 0; i < FFT_N; i++) {
        tw_c[i] = cosf(2.0f * PI * (float)i / RV_SAMPLES);
        tw_s[i] = sinf(2.0f * PI * (float)i / RV_SAMPLES);
        int r = 0;
        for (int b = 1, k = i; b < FFT_N; b <<= 1, k >>= 1) {
            r = r << 1 | (k & 1);
        }
        rev[i] = (uint16_t)r;
    }
    tables = 1;
}

/* How loud each frequency is: a full scale tone is 1. */
static void
spectrum(const int16_t* pcm) {
    for (int i = 0; i < FFT_N; i++) {
        const int k = rev[i];
        fr[i] = (float)pcm[2 * k] * win[2 * k];
        fi[i] = (float)pcm[2 * k + 1] * win[2 * k + 1];
    }
    for (int len = 1; len < FFT_N; len <<= 1) {
        const int step = FFT_N / len; /* in tables of half a turn */
        for (int j = 0; j < len; j++) {
            const float c = tw_c[j * step], s = tw_s[j * step];
            for (int a = j; a < FFT_N; a += 2 * len) {
                const int b = a + len;
                const float x = fr[b] * c + fi[b] * s, y = fi[b] * c - fr[b] * s;
                fr[b] = fr[a] - x, fi[b] = fi[a] - y;
                fr[a] += x, fi[a] += y;
            }
        }
    }
    mag[0] = 0;
    for (int k = 1; k < FFT_N; k++) { /* the real signal's spectrum out of the two halves */
        const int m = FFT_N - k;
        const float er = 0.5f * (fr[k] + fr[m]), ei = 0.5f * (fi[k] - fi[m]), or = 0.5f * (fi[k] + fi[m]), oi = 0.5f * (fr[m] - fr[k]);
        const float x = er + or * tw_c[k] + oi * tw_s[k], y = ei + oi * tw_c[k] - or * tw_s[k];
        mag[k] = sqrtf(x * x + y * y);
    }
}

static void
listen(const int16_t* pcm, int hz, float dt) {
    static float raw[MAX_BANDS];
    if (!tables) {
        make_tables();
    }
    mu.dt = dt;
    mu.t += dt;
    mu.beat = 0;
    static int was_hz, skip;
    if (hz > 0) {
        skip = hz == was_hz && !skip && dt < 0.022f; /* at 60 frames a second every other one: 30 times a second is plenty for the eye */
        if (!skip) {
            spectrum(pcm);
        }
    } else {
        memset(mag, 0, sizeof(mag));
    }
    was_hz = hz;
    /* bands: each as wide in octaves as the next, 50 Hz to 14 kHz */
    const float bin = hz > 0 ? (float)hz / RV_SAMPLES : 43.0f, ratio = powf(14000.0f / 50.0f, 1.0f / (float)mu.n);
    float f = 50.0f, most = 0;
    for (int i = 0; i < mu.n; i++) {
        const float next = f * ratio;
        const float a = f / bin, b = next / bin;
        float v = 0;
        if (b - a < 1.0f) { /* narrower than a line of the spectrum: between two of them */
            const float at = 0.5f * (a + b);
            const int k = (int)at;
            v = k + 1 < FFT_N ? mag[k] + (mag[k + 1] - mag[k]) * (at - (float)k) : 0;
        } else {
            for (int k = (int)a; k <= (int)b && k < FFT_N; k++) {
                v = mag[k] > v ? mag[k] : v;
            }
        }
        v *= sqrtf(f * (1.0f / 200.0f)); /* music has less in the high notes: lifted 3 dB an octave */
        raw[i] = v;
        most = v > most ? v : most;
        f = next;
    }
    mu.top *= 1.0f - 0.15f * dt;
    mu.top = most > mu.top ? most : mu.top < 0.004f ? 0.004f : mu.top;

    const float rise = clampf(22.0f * dt, 0, 1);
    float sum = 0, soft_sum = 0, low = 0;
    const int nlow = mu.n / 6 > 0 ? mu.n / 6 : 1;
    for (int i = 0; i < mu.n; i++) {
        const float part = raw[i] / mu.top;
        /* 45 dB from nothing to the top */
        float l = part > 0.0056f ? 1.0f + log10f(part) * (1.0f / 2.25f) : 0;
        if (i < nlow) {
            low += l;
        }
        l = l < mu.lv[i] - 1.8f * dt ? mu.lv[i] - 1.8f * dt : l;
        mu.lv[i] = clampf(l, 0, 1);
        const float p = mu.pk[i] - 0.4f * dt;
        mu.pk[i] = mu.lv[i] > p ? mu.lv[i] : p;
        float s = sqrtf(part);
        s = s > mu.soft[i] ? mu.soft[i] + (s - mu.soft[i]) * rise : s < mu.soft[i] - 1.6f * dt ? mu.soft[i] - 1.6f * dt : s;
        mu.soft[i] = clampf(s, 0, 1);
        sum += mu.lv[i];
        soft_sum += mu.soft[i];
    }
    mu.loud = sum / (float)mu.n;
    mu.soft_loud = soft_sum / (float)mu.n;
    /* a beat: the low notes clearly over what they have been */
    mu.bass = mu.bass * 0.5f + low / (float)nlow * 0.5f;
    mu.since += dt;
    float kick = 0;
    for (int k = 1; k <= 1 + (int)(110.0f / bin); k++) {
        kick = mag[k] > kick ? mag[k] : kick;
    }
    mu.kick_top *= 1.0f - 0.15f * dt;
    mu.kick_top = kick > mu.kick_top ? kick : mu.kick_top < 0.004f ? 0.004f : mu.kick_top;
    mu.kick = mu.kick * 0.4f + kick / mu.kick_top * 0.6f;
    if (mu.kick > mu.kick_avg * 1.25f + 0.06f && mu.since > 0.28f) {
        mu.beat = 1;
        mu.beats++;
        mu.since = 0;
        mu.glow = 1;
    }
    mu.kick_avg += (mu.kick - mu.kick_avg) * clampf(2.4f * dt, 0, 1);
    mu.glow = mu.glow > 2.5f * dt ? mu.glow - 2.5f * dt : 0;
    for (int i = 0; i < 128; i++) { /* from where the wave goes up through zero, so that it stands still */
        static int from;
        if (i == 0) {
            from = 0;
            for (int k = 1; hz > 0 && k < RV_SAMPLES - 128 * 4; k++) {
                if (pcm[k - 1] < 0 && pcm[k] >= 0) {
                    from = k;
                    break;
                }
            }
        }
        mu.pcm[i] = hz > 0 ? (float)pcm[from + i * 4] * (1.0f / 32768.0f) : 0;
    }
}

/* ---- drawing ------------------------------------------------------------------------------------------------------------ */

static const bscene_sink* out;
static float out_depth;
static int out_alpha; /* of 256 */

/* The picture of the BIOS's waves without its colour, mirrored at its edges so that it goes on for ever. It drifts slowly. */
static const bscene_texref wave = {BSCENE_TEX_TEXLIST, RV_TEXLIST, 0, NJ_TEX_FLIP_U | NJ_TEX_FLIP_V};
static float drift_u, drift_v;

/* Everything goes through here; changes the corners it is given. */
static void
emit(bscene_vtx* v, int n, bscene_texref tex) {
    const float depth = out_depth;
    const uint32_t a256 = (uint32_t)out_alpha;
    if (a256 < 256) {
        for (int i = 0; i < n; i++) {
            v[i].invw *= depth;
            v[i].argb = (v[i].argb & 0x00FFFFFFu) | ((v[i].argb >> 24) * a256 >> 8) << 24;
        }
    } else if (depth != 1.0f) {
        for (int i = 0; i < n; i++) {
            v[i].invw *= depth;
        }
    }
    out->strip(out->user, v, n, tex);
}
static float flat_z; /* each flat piece a little in front of the one before: the PVR sorts by depth */

typedef struct {
    float x, y, z;
} v3;

/* y goes down, z away from the eye */
static struct {
    v3 eye, right, down, ahead;
    float roll_c, roll_s;
} cam;
#define FOCAL 470.0f
#define NEAR 0.18f
#define DEPTH 0.025f /* 1/z times this is what the PVR gets: over the backdrop (0.001) up to 25 away, under the panes (0.4) */

static void
cam_look(v3 eye, v3 at) {
    v3 a = {at.x - eye.x, at.y - eye.y, at.z - eye.z};
    const float n = 1.0f / sqrtf(a.x * a.x + a.y * a.y + a.z * a.z), h = 1.0f / sqrtf(a.x * a.x + a.z * a.z + 1e-9f);
    cam.eye = eye;
    cam.right = (v3){a.z * h, 0, -a.x * h};
    a = (v3){a.x * n, a.y * n, a.z * n};
    cam.ahead = a;
    cam.down = (v3){a.y * cam.right.z, a.z * cam.right.x - a.x * cam.right.z, -a.y * cam.right.x}; /* ahead x right */
    cam.roll_c = 1, cam.roll_s = 0;
}

static void
cam_roll(float a) {
    cam.roll_c = cosf(a), cam.roll_s = sinf(a);
}

/* 0 when it is behind the eye */
static inline __attribute__((always_inline)) int
project(v3 p, bscene_vtx* v) {
    const float x = p.x - cam.eye.x, y = p.y - cam.eye.y, z = p.z - cam.eye.z;
    const float d = x * cam.ahead.x + y * cam.ahead.y + z * cam.ahead.z;
    if (d < NEAR) {
        v->invw = 0;
        return 0;
    }
    const float iw = 1.0f / d, k = FOCAL * iw;
    const float a = (x * cam.right.x + y * cam.right.y + z * cam.right.z) * k, b = (x * cam.down.x + y * cam.down.y + z * cam.down.z) * k;
    v->x = 320.0f + a * cam.roll_c - b * cam.roll_s;
    v->y = 240.0f + a * cam.roll_s + b * cam.roll_c;
    v->invw = iw * DEPTH;
    v->oargb = 0;
    return 1;
}

static int
on_screen(const bscene_vtx* v, int n) {
    int l = 0, r = 0, t = 0, b = 0;
    for (int i = 0; i < n; i++) {
        l += v[i].x < 0, r += v[i].x > 640, t += v[i].y < 0, b += v[i].y > 480;
    }
    return l < n && r < n && t < n && b < n;
}

/* ---- the water ---------------------------------------------------------------------------------------------------------- */

/* What was heard when each ring was made; the last one is now. */
#define HIST_ROWS 28
#define HIST_COLS 32
static float hist[HIST_ROWS][HIST_COLS];
static float travel, phase; /* how far the tunnel has gone, and since its last ring */
static float spin, pace; /* the tunnel's angle and speed */

static uint32_t
mix(uint32_t a, uint32_t b, float k) {
    const uint32_t f = (uint32_t)(int)(clampf(k, 0, 1) * 256.0f), g = 256u - f; /* two channels at a time */
    const uint32_t rb = ((a & 0x00FF00FFu) * g + (b & 0x00FF00FFu) * f) >> 8 & 0x00FF00FFu;
    return rb | (((a >> 8 & 0x00FF00FFu) * g + (b >> 8 & 0x00FF00FFu) * f) & 0xFF00FF00u);
}

/* How much of the deep's colour a ring of the tube has: none near the eye, all of it at the far end. */
static float
deep(float z) {
    const float f = clampf((z - 0.7f) * (1.0f / 3.9f), 0, 1);
    return f * f * (3.0f - 2.0f * f);
}
/* Behind the menu everything is thinner, but not the deep: nothing is to be seen through it. The alpha of a corner for emit_own(). */
static float
own_alpha(float fog) {
    const float a = (float)out_alpha * (1.0f / 256.0f);
    return a + (1.0f - a) * fog;
}
static void
emit_own(bscene_vtx* v, int n, bscene_texref tex) {
    const int was = out_alpha;
    out_alpha = 256;
    emit(v, n, tex);
    out_alpha = was;
}
/* The far end of a tube, closed with the deep's colour (the wall's picture is about this bright on average) */
#define DEEP_PICTURE 0.66f
static void
tube_end(const bscene_vtx* ring_v, int n, uint32_t c) {
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    bscene_vtx v[32]; /* n is at most that */
    int k = 0;
    for (int i = 0, j = n - 1; i <= j; i++, j--) {
        v[k++] = ring_v[i];
        if (i != j) {
            v[k++] = ring_v[j];
        }
    }
    for (int i = 0; i < n; i++) {
        if (v[i].invw <= 0) {
            return;
        }
        v[i].invw *= 0.98f; /* just behind the wall */
        v[i].argb = c;
        v[i].oargb = 0;
    }
    emit_own(v, n, none);
}

static v3
tube(float z) {
    return (v3){sinf(z * 0.33f) * 0.55f + sinf(z * 0.11f) * 0.4f, cosf(z * 0.27f) * 0.38f, 0};
}

static float ang[3];
static v3
rotated(v3 p, const float* s, const float* c) {
    v3 q = {p.x, p.y * c[0] - p.z * s[0], p.y * s[0] + p.z * c[0]};
    q = (v3){q.x * c[1] + q.z * s[1], q.y, q.z * c[1] - q.x * s[1]};
    return (v3){q.x * c[2] - q.y * s[2], q.x * s[2] + q.y * c[2], q.z};
}

/* Flow: one set of rings that is water or a tube. On the water they run out from under the disc, thin lines on the BIOS's own waves. Then
 * the camera goes up and over until it looks straight down on the water (visuals.c moves the BIOS's waves the same way: rv_over_water), the
 * middle sinks and the water is the wall of the tunnel; and back again. Every ring keeps the shape the sound had when it was made. */
#define FL_R 28
#define FL_N 32
#define FL_STAY 20.0f /* seconds as one of them, then the next beat */
#define FL_TURN 8.0f  /* seconds from one to the other */
static float flow_m, flow_clock; /* 0 water ... 1 tunnel */
static int rings_on = 1;     /* the lines of the sound on the water are wanted (rv_rings) ... */
static float rings_in = 1.0f; /* ... and how much of them there is */
static float flow_over, flow_deep; /* how far the camera is over the water, then how far it has sunk */
static int flow_to, flow_count;
/* What the water turns into: nothing, the tunnel, a blob that grows spikes (after Pulse), winds into a helix, or takes the shapes of Objects;
 * or the tunnel and the blob in turns, the blob with all of its forms, one flowing into the next */
enum { FLOW_NONE, FLOW_TUNNEL, FLOW_PULSE, FLOW_HELIX, FLOW_SHAPES, FLOW_ALL };
static int flow_kind, flow_blob; /* flow_blob: it is the blob's turn */
static float blob_m, blob_clock; /* 0 water ... 1 floating; seconds since it floats */
static float blob_calm;         /* 0 loud ... 1 calm: the spikes sink back into the skin */
static float blob_form[3];       /* how much it is spikes, helix, a shape; none of them: round */
enum { FORM_SPIKES, FORM_HELIX, FORM_SHAPE };
#define FORM_TIME 20.0f  /* each, when they follow each other */
#define SHAPE_TIME 8.0f
#define N_SHAPES 4
static int blob_shape;   /* which one now; it turns into it from the one before */
static float blob_turn;  /* 0 the one before ... 1 this one */

static float
ease(float x) { /* gently at both ends */
    x = clampf(x, 0, 1);
    return x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f);
}
static void
flow_step(void) {
    static const float floats[] = {0, 0, 41.0f, 32.0f, 9.0f + N_SHAPES * SHAPE_TIME, 9.0f + 2 * FORM_TIME + N_SHAPES * SHAPE_TIME};
    if (flow_kind != FLOW_ALL) {
        flow_blob = flow_kind >= FLOW_PULSE;
    }
    if (flow_kind == FLOW_NONE) {
        flow_to = 0, flow_m = 0;
    } else {
        const float stay = (flow_to && flow_blob ? floats[flow_kind] : flow_blob ? FL_STAY * 0.6f : FL_STAY) + FL_TURN;
        flow_clock += mu.dt;
        if (flow_clock > stay && (mu.beat || flow_clock > stay + 4.0f)) {
            flow_to = !flow_to, flow_clock = 0;
            if (flow_to && flow_kind == FLOW_ALL) {
                flow_blob = !flow_blob;
            }
        }
        flow_m = clampf(flow_m + (flow_to ? mu.dt : -mu.dt) * (1.0f / FL_TURN), 0, 1);
    }
    flow_over = flow_blob ? 0 : ease(flow_m * (1.0f / 0.60f));
    flow_deep = flow_blob ? 0 : ease((flow_m - 0.45f) * (1.0f / 0.55f));
    blob_m = flow_blob ? flow_m : 0;
    blob_clock = blob_m >= 1 ? blob_clock + mu.dt : 0;
    if (flow_blob) { /* round at first, its forms, and round again before it falls back */
        const float t = blob_clock - 4.0f, last = floats[flow_kind] - 5.0f;
        int form = -1;
        if (flow_to && t > 0 && blob_clock < last) {
            form = flow_kind == FLOW_ALL ? (t < FORM_TIME ? FORM_SPIKES : t < 2.0f * FORM_TIME ? FORM_HELIX : FORM_SHAPE) : flow_kind - FLOW_PULSE;
        }
        /* the spikes are the music's: none when it is silent or soft, and now and then the blob is round for a while */
        const float soft_now = clampf((0.30f - mu.soft_loud) * 6.0f, 0, 1);
        blob_calm += clampf(soft_now - blob_calm, -2.5f * mu.dt, 0.8f * mu.dt);
        if (form == FORM_SPIKES && flow_kind == FLOW_PULSE && fmodf(t, 16.0f) < 5.0f) {
            form = -1;
        }
        for (int i = 0; i < 3; i++) {
            blob_form[i] = clampf(blob_form[i] + (i == form ? 0.30f : -0.30f) * mu.dt, 0, 1);
        }
        if (form == FORM_SHAPE) {
            const int want = (int)((t - (flow_kind == FLOW_ALL ? 2.0f * FORM_TIME : 0)) * (1.0f / SHAPE_TIME)) % N_SHAPES;
            if (want != blob_shape) {
                blob_shape = want, blob_turn = 0;
            }
        }
        blob_turn = clampf(blob_turn + mu.dt * 0.4f, 0, 1);
        for (int i = 0; i < 3; i++) {
            ang[i] = turn(ang[i] + mu.dt * (0.35f + 0.1f * (float)i) * (0.6f + mu.loud * 1.4f));
        }
    }
    spin = turn(spin + mu.dt * (0.5f + mu.loud * 1.6f + mu.glow * 0.5f));
    const float water = 0.55f + 0.7f * mu.glow, tube_pace = 1.4f + mu.loud * 4.0f + mu.glow * 1.5f;
    pace = pace * 0.92f + (water + (tube_pace - water) * flow_deep) * 0.08f;
    travel += mu.dt * pace;
    travel = travel > 1140.0f ? travel - 1140.0f : travel;
    phase += mu.dt * pace;
    while (phase >= 0.3f) {
        phase -= 0.3f;
        flow_count++;
        memmove(hist[0], hist[1], sizeof(hist[0]) * (FL_R - 1));
        for (int i = 0; i < FL_N; i++) {
            hist[FL_R - 1][i] = mu.lv[i < FL_N / 2 ? i : FL_N - 1 - i];
        }
    }
}
static void flow_water_step(void) { flow_kind = FLOW_NONE; flow_step(); }
static void flow_tunnel_step(void) { flow_kind = FLOW_TUNNEL; flow_step(); }
static void flow_pulse_step(void) { flow_kind = FLOW_PULSE; flow_step(); }
static void flow_helix_step(void) { flow_kind = FLOW_HELIX; flow_step(); }
static void flow_shapes_step(void) { flow_kind = FLOW_SHAPES; flow_step(); }
static void flow_all_step(void) { flow_kind = FLOW_ALL; flow_step(); }

/* The BIOS's lens and where its water lies: 390.6 units away, seen 11.25 degrees from the side. */
#define SEA_LENS 4000.0f
#define SEA_FAR 390.625f
#define SEA_PITCH 0.19635f

static uint32_t sea_ground = 0xFF4060C0u, sea_tint = 0xFFFFFFu;
void
rv_water_colours(uint32_t ground, uint32_t tint) {
    sea_ground = ground | 0xFF000000u;
    sea_tint = tint & 0xFFFFFFu;
}
static const bscene_texref sea = {BSCENE_TEX_GBIX, 7, 0, NJ_TEX_FLIP_U | NJ_TEX_FLIP_V}; /* the BIOS's picture of the waves as it is */

static void
flow_draw(int colours) {
    static float cs[FL_N + 1], sn[FL_N + 1];
    static bscene_vtx ring3[FL_R][FL_N + 1];
    static float heard[FL_R][FL_N + 1];
    static const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    if (cs[0] == 0) {
        round_table(cs, sn, FL_N);
    }
    rings_in += ((float)rings_on - rings_in) * 0.06f;
    if (fabsf((float)rings_on - rings_in) < 0.01f) {
        rings_in = (float)rings_on;
    }
    const float over = flow_over, m = flow_deep, skin = ease(m * 1.7f), line = (1.0f - ease(m * 1.35f)) * (1.0f - 0.55f * ease(blob_m)) * rings_in;
    const float pitch = SEA_PITCH + over * (PI * 0.5f - SEA_PITCH), sp = sinf(pitch), cp = cosf(pitch), mid = 334.0f + (240.0f - 334.0f) * over;
    const uint32_t end = colours ? hsv(mu.t * 0.025f + 0.30f, 0.85f, 0.09f, 1) : sea_ground;
    const float du = colours ? 4.0f / FL_N : 2.0f / FL_N, dv = colours ? 0.25f : 0.125f; /* the water's picture is larger */
    cam_look((v3){0, 0, 0}, (v3){0, 0, 1});
    cam_roll(sinf(mu.t * 0.23f) * 0.9f * m);
    const v3 here = tube(travel);
    const float water = 1.0f - m, fog_by = ease(m * 1.6f), glow8 = mu.glow * 0.08f;
    const float rc = cam.roll_c, rs = cam.roll_s;
    for (int k = 0; k < FL_R; k++) {
        if (skin <= 0.004f && (k + flow_count) % 3) {
            continue; /* only lines, and this is none */
        }
        const float z = 0.6f + (float)k * 0.3f - phase, age = (float)(FL_R - 1 - k) + phase * (1.0f / 0.3f); /* rings since it was made */
        const float r0 = 12.0f + age * 15.0f, r1 = 6.0f + r0 * 0.14f, fog = deep(colours ? z : z * 0.75f) * fog_by;
        const float thick = own_alpha(fog) * skin, tv = (float)((k + flow_count) & 31) * dv;
        /* the eye looks along the tube, so all of a ring is at one depth */
        const float tz = 1.0f / z, tk = FOCAL * tz * m, tw = 0.0032f * water + tz * DEPTH * m;
        v3 at = {0, 0, 0};
        if (m > 0) {
            at = tube(travel + z);
            at.x -= here.x, at.y -= here.y;
        }
        for (int i = 0; i <= FL_N; i++) {
            const float l = hist[k][i < FL_N ? i : 0];
            bscene_vtx* v = &ring3[k][i];
            heard[k][i] = l;
            float x = 0, y = 0;
            if (m > 0) {
                const float r = 0.62f + l * 0.4f, a = (at.x + cs[i] * r) * tk, b = (at.y + sn[i] * r) * tk;
                x = 320.0f * m + a * rc - b * rs, y = 240.0f * m + a * rs + b * rc;
            }
            if (water > 0) {
                /* on the water, seen by the camera where it is now: a louder part of the ring is wider and stands up a little */
                const float q = (r0 + l * r1) * (SEA_FAR / SEA_LENS), h = 0.8f * l, qs = q * sn[i];
                const float s = SEA_LENS / (SEA_FAR - qs * cp - h * sp);
                x += (320.0f + q * cs[i] * s) * water, y += (mid + (qs * sp - h * cp) * s) * water;
            }
            v->x = x, v->y = y, v->invw = tw;
            v->oargb = 0;
            if (skin <= 0.004f) {
                continue; /* no wall: no colours */
            }
            v->u = (float)i * du, v->v = tv;
            if (!colours) {
                /* The picture over the ground as the BIOS lays it there (150 of 255 of it), more where the sound was loud. In the deep only the
                 * ground is left: added as the offset colour, so it is exactly the background's. */
                const float part = (0.50f + l * 0.42f + glow8) * (1.0f - fog);
                v->argb = with_alpha(dimmed(sea_tint, part), thick);
                v->oargb = dimmed(sea_ground & 0xFFFFFFu, 1.0f - part);
                continue;
            }
            /* first it is the BIOS's water, the colours come as it sinks */
            const float lit = 0.30f + l * 0.70f + mu.glow * 0.2f;
            const uint32_t c = mix(rgba(0.42f + l * 0.2f, 0.62f + l * 0.2f, 1, 1), hsv(mu.t * 0.025f + l * 0.35f + (float)k * 0.012f, 0.8f - l * 0.3f, lit, 1), m);
            v->argb = with_alpha(mix(c, end, fog), thick);
        }
    }
    bscene_vtx s[2 * (FL_N + 1)];
    if (skin > 0.004f) {
        /* its middle has the last ring's colour, whatever that is on the way down */
        const uint32_t last = mix(ring3[FL_R - 1][0].argb, ring3[FL_R - 1][FL_N / 2].argb, 0.5f);
        tube_end(ring3[FL_R - 1], FL_N, with_alpha(colours ? dimmed(last, DEEP_PICTURE) : end, skin));
        for (int k = 0; k + 1 < FL_R; k++) {
            for (int i = 0; i <= FL_N; i++) {
                s[2 * i] = ring3[k][i], s[2 * i + 1] = ring3[k + 1][i];
            }
            if (on_screen(s, 2 * (FL_N + 1))) {
                /* the picture's rows go round after 32 of them: the strip across that place goes on instead of back */
                const float v0 = s[0].v, v1 = s[1].v < v0 ? s[1].v + 32.0f * dv : s[1].v;
                for (int i = 0; i <= FL_N; i++) {
                    s[2 * i].v = v0, s[2 * i + 1].v = v1;
                }
                emit_own(s, 2 * (FL_N + 1), colours ? wave : sea);
            }
        }
    }
    if (line > 0.004f) {
        const float flat = 0.35f + 0.65f * over; /* a line seen from the side is thinner, but never less than a pixel */
        for (int k = 0; k < FL_R; k++) {
            if ((k + flow_count) % 3) {
                continue; /* every third ring is a line */
            }
            const float age = (float)(FL_R - 1 - k) + phase * (1.0f / 0.3f), a = line * clampf(age * 0.25f, 0, 1) * clampf(((float)FL_R - age) * 0.12f, 0, 1);
            for (int wide = 1; wide >= 0; wide--) {
                flat_z += 2e-6f;
                for (int i = 0; i <= FL_N; i++) {
                    const bscene_vtx* v = &ring3[k][i];
                    const float near = sn[i] * (1.0f - over), half = (wide ? 6.0f : 1.5f) * (1.0f + 0.35f * near);
                    const float aa = a * (wide ? 0.20f : 0.95f) * (0.62f + 0.38f * (near + over));
                    const uint32_t c = colours ? hsv(mu.t * 0.025f + heard[k][i] * 0.35f + (float)(k + flow_count) * 0.012f, 0.55f, 1, aa) : rgba(0.86f, 0.97f, 1, aa);
                    s[2 * i] = (bscene_vtx){v->x - cs[i] * half, v->y - sn[i] * half * flat, v->invw + flat_z - 0.003f, 0, 0, c, 0};
                    s[2 * i + 1] = (bscene_vtx){v->x + cs[i] * half, v->y + sn[i] * half * flat, v->invw + flat_z - 0.003f, 0, 0, c, 0};
                }
                emit(s, 2 * (FL_N + 1), none);
            }
        }
    }
}
/* What is plugged in, around the blob: a controller for each port with one, its memory cards beside it, all on one ring that goes round, in
 * front of the blob and behind it. Turning a model is the expensive part, so there are two poses of each kind at most (only those that are
 * wanted), one of them turned a step further in a frame; each thing is rolled its own way on the screen. */
static const rv_things* thing;
static int around_pads, around_cards; /* bits: ports A to D; A1 A2 B1 ... D2 */
void
rv_set_things(const rv_things* t) {
    thing = t;
}
void
rv_rings(int on) {
    rings_on = on != 0;
}
void
rv_around(int pads, int cards) {
    around_pads = pads & 15, around_cards = cards & 255;
}
static float blob_x, blob_y; /* its middle on the screen (blob_draw) */
static void
around_draw(void) {
    static float pad_in[4], card_in[8], at_port[4]; /* there: 0 ... 1, plugging in and out is smooth; where on the ring */
    static float ring;
    static int posed;
    static unsigned turn_no;
    const float k6 = clampf(6.0f * mu.dt, 0, 1), out_by = ease((blob_m - 0.55f) * (1.0f / 0.45f));
    int ports = 0, n = 0, wanted = 0;
    for (int p = 0; p < 4; p++) {
        ports += (around_pads >> p & 1) || (around_cards >> (2 * p) & 3);
    }
    ring = turn(ring + mu.dt * (0.45f + 0.9f * mu.soft_loud));
    for (int p = 0; p < 4; p++) {
        const int here = (around_pads >> p & 1) || (around_cards >> (2 * p) & 3);
        const float to = (float)n * (2.0f * PI) / (float)(ports ? ports : 1);
        if (here) {
            const int is_new = pad_in[p] + card_in[2 * p] + card_in[2 * p + 1] < 0.01f;
            at_port[p] = is_new ? to : at_port[p] + (to - at_port[p]) * k6;
            n++;
        }
        pad_in[p] += ((float)(around_pads >> p & 1) - pad_in[p]) * k6;
        wanted |= pad_in[p] > 0.02f ? 1 << (p & 1) : 0;
        for (int c = 2 * p; c < 2 * p + 2; c++) {
            card_in[c] += ((float)(around_cards >> c & 1) - card_in[c]) * k6;
            wanted |= card_in[c] > 0.02f ? 4 << (c & 1) : 0;
        }
    }
    if (!thing || !wanted || out_by <= 0.01f) {
        return;
    }
    for (int k = 0, left = 1; k < 4 && (left || (wanted & ~posed)); k++) {
        const int slot = (int)(turn_no++ & 3);
        if (!(wanted >> slot & 1) || (!left && (posed >> slot & 1))) {
            continue;
        }
        const float w = mu.t + (float)slot * 2.1f, rot[3] = {24.0f * sinf(w * 0.7f), 42.0f * sinf(w * 1.1f), 0}; /* they have no back: they swing */
        thing->pose(slot, slot < 2 ? RV_PAD : RV_CARD, rot);
        posed |= 1 << slot;
        left -= left > 0;
    }
    const float sp = sinf(SEA_PITCH), cp = cosf(SEA_PITCH), radius = (120.0f + 95.0f * out_by) * (1.0f + 0.06f * mu.bass + 0.05f * mu.glow), alpha = own_alpha(0.5f);
    for (int i = 0; i < 12; i++) { /* the four controllers, then the cards */
        const int c = i - 4, p = i < 4 ? i : c >> 1, slot = i < 4 ? p & 1 : 2 + (c & 1);
        const float in = (i < 4 ? pad_in[p] : card_in[c]) * out_by;
        if (in < 0.02f) {
            continue;
        }
        const float a = ring + at_port[p] + (i < 4 ? 0 : c & 1 ? 0.50f : -0.50f), l = mu.lv[(3 * i + 1) % mu.n];
        const float x = cosf(a) * radius, z = sinf(a) * radius;
        /* the ring leans, and the two cards of a port are not at the same height: room for all twelve */
        const float y = 0.17f * x + 0.10f * z + (i < 4 ? 0 : c & 1 ? 20.0f : -24.0f) + 7.0f * sinf(mu.t * 1.3f + (float)i * 1.9f) - 14.0f * l;
        const float zz = z * cp - y * sp, k = 1.0f / (1.0f - zz * 0.0011f);
        thing->draw(slot, blob_x + x * k, blob_y + (y * cp + z * sp) * k, (i < 4 ? 33.0f : 27.0f) * (1.0f + 0.25f * l) * in * k, 0.35f * sinf(mu.t * 0.6f + (float)i * 2.3f),
                    (0.0040f + zz * 0.000003f) * out_depth, alpha, out);
    }
}

/* The blob. It comes up through the surface: what is below the waterline is laid flat on it, so the skin ends exactly there, with a bright
 * line around it; at the foot the water is pulled up with it, then it tears off and is a drop. It is one skin of rows and columns, and every
 * form is a place for each of its points, so that any of them flows into any other: round, Pulse's spikes (the bass swells it, each row is as
 * long as its band is loud), a helix of two ridges, and shapes of Objects. It has the BIOS's picture and colours and can be seen through: first
 * its far side, then the near one, which is clearer in the middle than at the rim. */
#define BL_R 20
#define BL_N 32
#define SURFACE_Y 346.0f /* on the screen, where it comes up */

/* A point of shape `s`, about 1 in size: `a` around, `f` 0..1 from one end to the other. A ring's and a knot's ends meet: the hole opens there. */
static v3
blob_surface(int s, float a, float f) {
    const float lat = f * PI, sl = sinf(lat), cl = -cosf(lat), v = (f + 0.5f) * 2.0f * PI;
    switch (s) {
        case 0: { /* star: five arms */
            const float k = 0.5f + 0.5f * cosf(5.0f * a), q = 0.52f + 0.62f * k * k;
            return (v3){q * sl * cosf(a), q * sl * sinf(a), cl * -0.36f}; /* the same way round as the others */
        }
        case 1: { /* ring */
            const float q = 0.76f + 0.30f * cosf(v);
            return (v3){q * cosf(a), 0.30f * sinf(v), q * sinf(a)};
        }
        case 2: { /* cube with round edges */
            const float x = sl * cosf(a), z = sl * sinf(a), x2 = x * x, y2 = cl * cl, z2 = z * z, m = 0.84f / powf(x2 * x2 * x2 + y2 * y2 * y2 + z2 * z2 * z2, 1.0f / 6.0f);
            return (v3){x * m, cl * m, z * m};
        }
        default: { /* knot */
            const float q = 0.74f + 0.28f * cosf(3.0f * a) + 0.17f * cosf(v);
            return (v3){q * cosf(2.0f * a), 0.38f * sinf(3.0f * a) + 0.17f * sinf(v), q * sinf(2.0f * a)};
        }
    }
}

/* nearly a sine, much quicker (two parabolas) */
static float
sway(float x) {
    x *= 1.0f / (2.0f * PI);
    x -= (float)(int)x;
    x = x < -0.5f ? x + 1.0f : x > 0.5f ? x - 1.0f : x;
    return x * (8.0f - 16.0f * (x < 0 ? -x : x));
}

static void
blob_side(const bscene_vtx row[BL_R + 1][BL_N + 1], int near_side, float alpha) {
    bscene_vtx s[2 * (BL_N + 1)];
    for (int j = 0; j < BL_R; j++) {
        int k = 0;
        for (int i = 0; i <= BL_N; i++) { /* runs of the pieces that look this way */
            const bscene_vtx *a0 = &row[j][i], *b0 = &row[j + 1][i];
            int seen = 0;
            if (i < BL_N) {
                const bscene_vtx *a1 = a0 + 1, *b1 = b0 + 1;
                const float area = (a1->x - b0->x) * (b1->y - a0->y) - (b1->x - a0->x) * (a1->y - b0->y);
                seen = near_side ? area < -0.05f : area > 0.05f;
            }
            if (seen || k) {
                s[k] = *a0, s[k + 1] = *b0;
                if (!near_side) {
                    s[k].argb = with_alpha(s[k].argb, alpha), s[k + 1].argb = with_alpha(s[k + 1].argb, alpha);
                }
                k += 2;
            }
            if (!seen && k) {
                if (k >= 4) {
                    emit_own(s, k, sea);
                }
                k = 0;
            }
        }
    }
}

static void
blob_draw(void) {
    static float cs[BL_N + 1], sn[BL_N + 1];
    static v3 p[BL_R + 1][BL_N + 1], shapes[N_SHAPES][BL_R + 1][BL_N + 1];
    static bscene_vtx row[BL_R + 1][BL_N + 1];
    if (blob_m <= 0) {
        return;
    }
    if (cs[0] == 0) {
        round_table(cs, sn, BL_N);
        for (int q = 0; q < N_SHAPES; q++) {
            for (int j = 0; j <= BL_R; j++) {
                for (int i = 0; i <= BL_N; i++) {
                    shapes[q][j][i] = blob_surface(q, (float)(i % BL_N) * (2.0f * PI / BL_N), (float)j * (1.0f / BL_R));
                }
            }
        }
    }
    const float spike = ease(blob_form[FORM_SPIKES]) * (1.0f - blob_calm), w = ease(blob_form[FORM_HELIX]), ob = ease(blob_form[FORM_SHAPE]), changing = ease(blob_turn);
    const float up_by = ease(blob_m), attached = 1.0f - ease((blob_m - 0.60f) * (1.0f / 0.16f)), in = clampf(blob_m * 4.0f, 0, 1);
    const float beat = 1.0f + 0.07f * mu.glow + 0.16f * mu.bass * spike + 0.10f * mu.bass * ob;
    const float wide = 100.0f * beat * (1.0f - 0.08f * w), tall = 98.0f * beat * (1.0f + 0.55f * w);
    /* its middle: from below the surface to where it floats */
    const float rest = 222.0f - 30.0f * w - 14.0f * spike + 11.0f * sinf(mu.t * 0.9f), cx = 320.0f + 24.0f * up_by * sinf(mu.t * 0.37f);
    const float cy = SURFACE_Y + 102.0f + (rest - SURFACE_Y - 102.0f) * up_by;
    const float sp = sinf(SEA_PITCH), cp = cosf(SEA_PITCH), lean = 0.32f * w + 0.08f * up_by * sinf(mu.t * 0.5f), sl = sinf(lean), cl = cosf(lean);
    blob_x = cx, blob_y = cy;
    const float line_y = (SURFACE_Y - cy) / cp; /* the surface, from its middle */
    const float wob = (0.05f + 0.15f * mu.soft_loud) * (1.0f - 0.6f * w - 0.6f * spike) * (1.0f - 0.7f * ob);
    const float s3[3] = {sinf(ang[0]), sinf(ang[1]), sinf(ang[2])}, c3[3] = {cosf(ang[0]), cosf(ang[1]), cosf(ang[2])}, size = 128.0f * beat;
    const v3(*from)[BL_N + 1] = (const v3(*)[BL_N + 1]) shapes[(blob_shape + N_SHAPES - 1) % N_SHAPES], (*to)[BL_N + 1] = (const v3(*)[BL_N + 1]) shapes[blob_shape];
    v3 rim[BL_N + 1];
    int cut = 0; /* columns that go through the surface */
    for (int i = 0; i <= BL_N; i++) {
        rim[i].z = 1e6f;
    }
    for (int j = 0; j <= BL_R; j++) {
        const float f = (float)j * (1.0f / BL_R), t = (f - 0.5f) * PI, body = cosf(t), y = sinf(t);
        const float off = f < 0.5f ? 1.0f - 2.0f * f : 2.0f * f - 1.0f; /* 0 at its waist, 1 at the ends */
        const float at = (off * 0.75f * spike + (f * 0.86f + 0.07f) * (1.0f - spike)) * (float)(mu.n - 1);
        const int b0 = (int)at, b1 = b0 + 1 < mu.n ? b0 + 1 : b0;
        const float l = mu.lv[b0] + (mu.lv[b1] - mu.lv[b0]) * (at - (float)b0);
        const float wind = spin + y * 3.3f * w, cw = cosf(wind), sw = sinf(wind);
        const float full = powf(body < 0 ? 0 : body, 1.0f - 0.45f * w); /* the helix is as thick at its ends */
        for (int i = 0; i <= BL_N; i++) {
            const float ridge = cs[i] * cs[i]; /* two sides of the helix; the corners wind along with them, so the ridges stay smooth */
            const float ca = cs[i] * cw - sn[i] * sw, sa = sn[i] * cw + cs[i] * sw, cb = ca * body, sb = sa * body;
            const float shape_r = 1.0f - w + w * (0.30f + ridge * (0.62f + 0.75f * l));
            const float wave_by = sway(cb * 2.3f + y * 3.1f + mu.t * 2.1f) + sway(sb * 2.9f - y * 2.2f + mu.t * 1.7f) + 0.6f * l * sway(5.0f * cb + 4.0f * y - mu.t * 3.0f);
            /* a spike at every fourth corner of every fourth row, those of the next such row between them */
            const int row4 = j & 3, turn4 = (i + (j >> 2 & 1) * 2) & 3;
            const float tip = spike * (row4 == 2 ? (turn4 == 0 ? 0.12f + 0.48f * l : 0) : (row4 & 1) && turn4 == 0 ? 0.03f + 0.15f * l : 0);
            const float q = full * wide * shape_r * (1.0f + wob * wave_by + tip);
            v3 o = {ca * q, y * tall * (1.0f + wob * 0.5f * wave_by + tip), sa * q};
            if (ob > 0) {
                const v3 *g0 = &from[j][i], *g1 = &to[j][i];
                const float k = size * (1.0f + 0.10f * (l - 0.4f) + wob * wave_by);
                const v3 g = rotated((v3){(g0->x + (g1->x - g0->x) * changing) * k, (g0->y + (g1->y - g0->y) * changing) * k, (g0->z + (g1->z - g0->z) * changing) * k}, s3, c3);
                o.x += (g.x - o.x) * ob, o.y += (g.y - o.y) * ob, o.z += (g.z - o.z) * ob;
            }
            float x = o.x * cl - o.y * sl, yy = o.x * sl + o.y * cl, z = o.z;
            if (attached > 0) { /* its lower end is held by the water, and pulls the water up around it */
                const float low = y > 0 ? y * y * y * attached : 0;
                yy = yy < line_y ? yy + (line_y - yy) * low : yy;
                const float high = line_y - yy, foot = high < 0 ? 1.0f : high < 60.0f ? (1.0f - high * (1.0f / 60.0f)) * (1.0f - high * (1.0f / 60.0f)) : 0;
                x *= 1.0f + 0.55f * foot * attached, z *= 1.0f + 0.55f * foot * attached;
            }
            if (yy >= line_y) { /* below the surface: laid on it */
                if (rim[i].z > 1e5f && j) {
                    const v3* above = &p[j - 1][i];
                    const float k = yy - above->y > 0.01f ? (line_y - above->y) / (yy - above->y) : 0;
                    rim[i] = (v3){above->x + (x - above->x) * k, line_y, above->z + (z - above->z) * k};
                    cut++;
                }
                yy = line_y;
            }
            p[j][i] = (v3){x, yy, z};
        }
    }
    for (int j = 0; j <= BL_R; j++) { /* seen a little from above, as the water is */
        for (int i = 0; i <= BL_N; i++) {
            v3* q = &p[j][i];
            *q = (v3){q->x, q->y * cp + q->z * sp, q->z * cp - q->y * sp};
        }
    }
    const float seen = in * own_alpha(0.4f), glow10 = 0.10f * mu.glow, du0 = 0.5f + drift_u, dv0 = 0.5f + drift_v;
    const uint32_t tint = sea_tint, ground = sea_ground & 0xFFFFFFu;
    for (int j = 0; j <= BL_R; j++) {
        const int j0 = j ? j - 1 : 0, j1 = j < BL_R ? j + 1 : BL_R;
        for (int i = 0; i <= BL_N; i++) {
            const v3 q = p[j][i], u0 = p[j][i ? i - 1 : BL_N - 1], u1 = p[j][i < BL_N ? i + 1 : 1], v0 = p[j0][i], v1 = p[j1][i];
            const v3 du = {u1.x - u0.x, u1.y - u0.y, u1.z - u0.z}, dv = {v1.x - v0.x, v1.y - v0.y, v1.z - v0.z};
            v3 n = {du.z * dv.y - du.y * dv.z, du.x * dv.z - du.z * dv.x, du.y * dv.x - du.x * dv.y}; /* outwards */
            float len = n.x * n.x + n.y * n.y + n.z * n.z;
            if (len < 1e-3f) { /* the two ends: away from the middle */
                n = q, len = q.x * q.x + q.y * q.y + q.z * q.z + 1e-3f;
            }
            len = 1.0f / sqrtf(len);
            n.x *= len, n.y *= len, n.z *= len;
            bscene_vtx* v = &row[j][i];
            const float k = 1.0f / (1.0f - q.z * 0.0011f);
            v->x = cx + q.x * k, v->y = cy + q.y * k;
            v->invw = 0.0040f + q.z * 0.000003f;
            /* the picture as if one looked through it: it follows the skin's slope */
            v->u = du0 + n.x * 0.42f + q.x * 0.0016f, v->v = dv0 + n.y * 0.42f + q.y * 0.0016f;
            float lit = n.x * -0.45f + n.y * -0.62f + n.z * 0.64f;
            lit = lit < 0 ? 0 : lit;
            const float rim_by = 1.0f - fabsf(n.z), shine = lit * lit * lit * lit, s4 = shine * shine * shine;
            const float part = clampf(0.36f + 0.36f * lit + glow10, 0, 1), low = 0.62f + 0.38f * lit;
            v->argb = with_alpha(dimmed(tint, part), seen * clampf(0.44f + 0.42f * rim_by + 0.5f * s4, 0, 1) * (attached > 0 ? 1.0f - attached * 0.65f * clampf(1.0f - (line_y * cp + q.z * sp - q.y) * 0.035f, 0, 1) : 1.0f));
            const uint32_t g = dimmed(ground, (1.0f - part) * low), hi = (uint32_t)(150.0f * s4 + 46.0f * rim_by * rim_by * (n.y < 0.3f ? 1.0f : 0.4f));
            /* the shine on all three, each no more than 255 */
            uint32_t rb = (g & 0x00FF00FFu) + hi * 0x00010001u, gr = (g >> 8 & 255) + hi, over8 = rb & 0x01000100u;
            rb = (rb | (over8 - (over8 >> 8))) & 0x00FF00FFu;
            v->oargb = rb | (gr > 255 ? 255 : gr) << 8;
        }
    }
    blob_side((const bscene_vtx(*)[BL_N + 1]) row, 0, 0.34f * in * own_alpha(0));
    blob_side((const bscene_vtx(*)[BL_N + 1]) row, 1, 1);
    if (cut >= BL_N + 1) { /* the waterline */
        const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
        bscene_vtx s[2 * (BL_N + 1)];
        float mx = 0, mz = 0;
        for (int i = 0; i < BL_N; i++) {
            mx += rim[i].x * (1.0f / BL_N), mz += rim[i].z * (1.0f / BL_N);
        }
        for (int wide_one = 1; wide_one >= 0; wide_one--) {
            for (int i = 0; i <= BL_N; i++) {
                const float dx = rim[i].x - mx, dz = rim[i].z - mz, d = 1.0f / (sqrtf(dx * dx + dz * dz) + 0.5f), out_by = wide_one ? 13.0f : 3.0f;
                const uint32_t c = rgba(0.90f, 0.98f, 1, in * own_alpha(0.3f) * (wide_one ? 0.38f : 0.85f) * (0.70f + 0.30f * dz * d));
                for (int e = 0; e < 2; e++) {
                    const float far_by = e ? out_by : -1.0f, x = rim[i].x + dx * d * far_by, z = rim[i].z + dz * d * far_by;
                    const float k = 1.0f / (1.0f - z * 0.0011f);
                    s[2 * i + e] = (bscene_vtx){cx + x * k, cy + (line_y * cp + z * sp) * k + (e ? 0.7f : -0.3f), 0.0039f + z * 0.000003f, 0, 0, e && wide_one ? with_alpha(c, 0) : c, 0};
                }
            }
            emit_own(s, 2 * (BL_N + 1), none);
        }
    }
}

static void d_flow_blue(void) { flow_draw(0); blob_draw(); around_draw(); }
static void d_flow(void) { flow_draw(1); }

/* ---- the list ----------------------------------------------------------------------------------------------------------- */

static const struct {
    const char* name;
    int bands;
    void (*step)(void);
    void (*draw)(void);
} all[] = {
    {"Ripples", 16, flow_water_step, d_flow_blue}, {"Ripples and tunnel", 16, flow_tunnel_step, d_flow_blue},
    {"Ripples and tunnel, colors", 16, flow_tunnel_step, d_flow}, {"Water pulse", 20, flow_pulse_step, d_flow_blue},
    {"Water helix", 20, flow_helix_step, d_flow_blue}, {"Water objects", 20, flow_shapes_step, d_flow_blue},
    {"Water, all of them", 20, flow_all_step, d_flow_blue},
};
#define COUNT ((int)(sizeof(all) / sizeof(all[0])))
static int running;

int
rv_count(void) {
    return COUNT;
}

int
rv_is_blob(int which) {
    return which >= 0 && which < COUNT && all[which].draw == d_flow_blue && all[which].step != flow_water_step && all[which].step != flow_tunnel_step;
}

const char*
rv_name(int which) {
    return which >= 0 && which < COUNT ? all[which].name : "";
}

void
rv_start(int which) {
    const float t = mu.t, top = mu.top;
    running = which >= 0 && which < COUNT ? which : 0;
    memset(&mu, 0, sizeof(mu));
    mu.n = all[running].bands;
    mu.t = t; /* colours go on; the scale is known already */
    mu.top = top;
    mu.kick_avg = 0.4f;
    memset(hist, 0, sizeof(hist));
    phase = pace = spin = 0;
    flow_m = flow_clock = 0;
    flow_to = 0;
    flow_over = flow_deep = blob_m = blob_clock = 0;
    blob_form[0] = blob_form[1] = blob_form[2] = 0;
    blob_shape = 0, blob_turn = 1;
    flow_blob = 1; /* the tunnel is first */
}

void
rv_over_water(rv_water* w) {
    w->over = flow_over;
    w->sky = 1.0f - ease(flow_over * 1.7f);
    w->gather = ease(blob_m);
    w->sea = (1.0f - ease(flow_deep * 1.8f)) * (1.0f - 0.35f * w->gather);
}

void
rv_step(const int16_t pcm[RV_SAMPLES], int hz, float dt) {
    dt = clampf(dt, 0.001f, 0.05f); /* after a pause, no jump */
    listen(pcm, hz, dt);
    all[running].step();
}

void
rv_draw(const bscene_sink* sink, float depth, float alpha) {
    out = sink;
    out_depth = depth;
    out_alpha = (int)(alpha * 256.0f);
    flat_z = 0.003f;
    drift_u = mu.t * 0.021f, drift_v = mu.t * 0.013f;
    drift_u -= 2.0f * (float)(int)(drift_u * 0.5f), drift_v -= 2.0f * (float)(int)(drift_v * 0.5f); /* round after two pictures: it is mirrored */
    all[running].draw();
}

/* ---- the screensaver with music ---------------------------------------------------------------------------------------------
 * The BIOS's screensaver is six balls of light, red, green, blue, yellow, magenta and white, each 300 / distance - 20 bright, added up on the
 * corners of a coarse net over a nearly black screen, at most 160 of 255. These are the flat visualizers done the same way: nothing but
 * light on a net, so that every one of them can turn into any other. */
#define LI_W 30
#define LI_H 22
#define LI_X0 -42.0f
#define LI_Y0 -42.0f
#define LI_DX (724.0f / LI_W)
#define LI_DY (564.0f / LI_H)
enum { LI_BALLS, LI_BARS, LI_SCOPE, LI_RINGS, LI_ORBIT, LI_MIRROR, LI_DOTS, LI_COUNT };
static float li_field[LI_H + 1][LI_W + 1][3];
static int li_now, li_before;
static float li_mix = 1, li_age;
static struct {
    float r, a;
    int colour;
} li_ring[6];
static const float li_colour[6][3] = {{1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}};

/* between the colours, `t` 0..1 from red to magenta */
static void
li_palette(float t, float c[3]) {
    t = clampf(t, 0, 0.9999f) * 4.0f;
    const int i = (int)t;
    const float f = t - (float)i;
    for (int k = 0; k < 3; k++) {
        c[k] = li_colour[i][k] + (li_colour[i + 1][k] - li_colour[i][k]) * f;
    }
}
/* the sound at `t` 0..1 from the low notes to the high ones */
static float
li_band(const float* v, float t) {
    const float at = clampf(t, 0, 1) * (float)(mu.n - 1);
    const int i = (int)at, i1 = i + 1 < mu.n ? i + 1 : i;
    float f = at - (float)i;
    f = f * f * (3.0f - 2.0f * f);
    return v[i] + (v[i1] - v[i]) * f;
}
/* one of the BIOS's balls: at x, y, `far` pixels in front of the net */
static void
li_ball(float x, float y, float far, float bright, const float c[3], float part, float least) { /* least: the BIOS's takes light away where it is far off (-20) */
    const float far2 = far * far, k = 3840.0f * bright;
    for (int j = 0; j <= LI_H; j++) {
        const float dy = LI_Y0 + (float)j * LI_DY - y, d1 = dy * dy + far2;
        for (int i = 0; i <= LI_W; i++) {
            const float dx = LI_X0 + (float)i * LI_DX - x;
            float f = k / sqrtf(dx * dx + d1) - 20.0f;
            f = (f < least ? least : f) * part;
            float* o = li_field[j][i];
            o[0] += f * c[0], o[1] += f * c[1], o[2] += f * c[2];
        }
    }
}

static void
li_add(int which, float part, const float balls[6][3]) {
    float c[3];
    switch (which) {
        case LI_BALLS: /* the BIOS's own, each as bright as its part of the sound */
            for (int b = 0; b < 6; b++) {
                li_ball(balls[b][0], balls[b][1], balls[b][2], 0.75f + 0.90f * li_band(mu.soft, (float)b * 0.18f) + 0.25f * mu.glow, li_colour[b], part, 0);
            }
            break;
        case LI_ORBIT:
            for (int b = 0; b < 6; b++) {
                const float l = li_band(mu.soft, (float)b * 0.18f), a = mu.t * 0.45f + (float)b * (PI / 3.0f), d = 80.0f + 130.0f * l;
                li_ball(320.0f + cosf(a) * d * 1.25f, 240.0f + sinf(a) * d, 30.0f, 0.95f + 0.8f * l, li_colour[b], part, 0);
            }
            break;
        case LI_DOTS:
            for (int b = 0; b < 6; b++) {
                const float l = li_band(mu.pk, (float)b * 0.19f);
                li_ball(70.0f + (float)b * 100.0f, 430.0f - l * l * 360.0f, 28.0f, 0.75f + 0.8f * li_band(mu.soft, (float)b * 0.19f), li_colour[b], part, 0);
            }
            break;
        case LI_RINGS:
            for (int q = 0; q < 6; q++) {
                if (li_ring[q].a <= 0) {
                    continue;
                }
                const float* col = li_colour[li_ring[q].colour];
                for (int j = 0; j <= LI_H; j++) {
                    const float dy = LI_Y0 + (float)j * LI_DY - 240.0f;
                    for (int i = 0; i <= LI_W; i++) {
                        const float dx = LI_X0 + (float)i * LI_DX - 320.0f, d = fabsf(sqrtf(dx * dx + dy * dy) - li_ring[q].r);
                        const float f = (6200.0f / (d + 26.0f) - 34.0f) * li_ring[q].a;
                        if (f > 0) {
                            float* o = li_field[j][i];
                            o[0] += f * part * col[0], o[1] += f * part * col[1], o[2] += f * part * col[2];
                        }
                    }
                }
            }
            li_ball(320, 240, 60.0f, 0.3f + 1.1f * mu.bass, li_colour[5], part, 0);
            break;
        default: /* what has a height at every x: bars, mirrored bars, the wave */
            for (int i = 0; i <= LI_W; i++) {
                const float x = LI_X0 + (float)i * LI_DX, t = clampf(x * (1.0f / 640.0f), 0, 1);
                const float l = which == LI_SCOPE ? 0 : li_band(mu.soft, t);
                const float wave_y = 240.0f + mu.pcm[(int)(t * 100.0f)] * 190.0f;
                li_palette(which == LI_SCOPE ? 0.5f + 0.5f * sinf(mu.t * 0.12f + t * 1.6f) : t, c);
                for (int j = 0; j <= LI_H; j++) {
                    const float y = LI_Y0 + (float)j * LI_DY;
                    float f, white;
                    if (which == LI_SCOPE) {
                        const float d = fabsf(y - wave_y);
                        f = 6400.0f / (d + 24.0f) - 22.0f, white = 1700.0f / (d + 12.0f) - 34.0f;
                    } else {
                        const float reach = which == LI_BARS ? 455.0f - y : fabsf(y - 240.0f), top = (which == LI_BARS ? 340.0f : 190.0f) * l + 8.0f;
                        const float in = clampf((top - reach) * (1.0f / 70.0f) + 0.5f, 0, 1), d = fabsf(top - reach);
                        f = 95.0f * in * in * (3.0f - 2.0f * in) * (0.45f + 0.55f * clampf(reach / top, 0, 1)) + 2600.0f / (d + 30.0f) - 26.0f, white = l * 1500.0f / (d + 14.0f) - 40.0f;
                    }
                    f = (f < 0 ? 0 : f) * part, white = (white < 0 ? 0 : white) * part;
                    float* o = li_field[j][i];
                    o[0] += f * c[0] + white, o[1] += f * c[1] + white, o[2] += f * c[2] + white;
                }
            }
            break;
    }
}

void
rv_lights(const bscene_sink* sink, const float balls[6][3], float music, float invw) {
    static const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    li_age += mu.dt;
    li_mix = clampf(li_mix + mu.dt * 0.4f, 0, 1);
    if (li_age > 28.0f && (mu.beat || li_age > 32.0f)) {
        li_before = li_now;
        li_now = (li_now + 1 + (int)(rnd() * (float)(LI_COUNT - 1))) % LI_COUNT;
        li_age = li_mix = 0;
    }
    for (int q = 0, made = !mu.beat; q < 6; q++) {
        if (li_ring[q].a > 0) {
            li_ring[q].r += 190.0f * mu.dt, li_ring[q].a -= 0.34f * mu.dt;
        } else if (!made) {
            li_ring[q].r = 10, li_ring[q].a = 1, li_ring[q].colour = mu.beats % 6, made = 1;
        }
    }
    memset(li_field, 0, sizeof(li_field));
    const float k = ease(li_mix) * music;
    if (k > 0) {
        li_add(li_now, k, balls);
    }
    if (music - k > 0.004f) {
        li_add(li_before, music - k, balls);
    }
    for (int b = 0; b < 6 && music < 1; b++) { /* on the way from and to the BIOS's own */
        li_ball(balls[b][0], balls[b][1], balls[b][2], 1, li_colour[b], 1.0f - music, -20.0f);
    }
    bscene_vtx v[2 * (LI_W + 1)];
    for (int j = 0; j < LI_H; j++) {
        for (int i = 0; i <= LI_W; i++) {
            for (int e = 0; e < 2; e++) {
                const float* f = li_field[j + e][i];
                uint32_t c = 220u << 24;
                for (int q = 0; q < 3; q++) {
                    c |= (uint32_t)clampf(f[q], 0, 160) << (16 - 8 * q);
                }
                v[2 * i + e] = (bscene_vtx){LI_X0 + (float)i * LI_DX, LI_Y0 + (float)(j + e) * LI_DY, invw, 0, 0, c, 0};
            }
        }
        sink->strip(sink->user, v, 2 * (LI_W + 1), none);
    }
}
