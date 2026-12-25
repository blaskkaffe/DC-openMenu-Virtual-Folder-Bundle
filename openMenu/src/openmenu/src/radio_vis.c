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
hue(float h, float a) {
    return hsv(h, 0.9f, 1.0f, a);
}

/* green, yellow, red */
static uint32_t
heat(float x, float a) {
    x = clampf(x, 0, 1);
    return x < 0.5f ? rgba(0.15f + 1.7f * x, 1, 0.25f - 0.3f * x, a) : rgba(1, 1.0f - 1.7f * (x - 0.5f), 0.1f, a);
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
    float soft[MAX_BANDS]; /* as lv with a softer rise and more weight on the loud ones: for the flat ones' heights */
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
static int boxes; /* in this frame: each shows another part of the picture */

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

#define FLAT_UV (1.0f / 320.0f) /* the picture on the flat ones: 320 pixels wide */

static void
box2(float x, float y, float w, float h, uint32_t top, uint32_t bottom) {
    if (w <= 0 || h <= 0) {
        return;
    }
    flat_z += 2e-6f;
    /* the picture lies still behind all of them, as if they were windows */
    const float u0 = x * FLAT_UV + drift_u, u1 = (x + w) * FLAT_UV + drift_u, v0 = y * FLAT_UV + drift_v, v1 = (y + h) * FLAT_UV + drift_v;
    bscene_vtx v[4] = {{x, y, flat_z, u0, v0, top, 0}, {x + w, y, flat_z, u1, v0, top, 0}, {x, y + h, flat_z, u0, v1, bottom, 0}, {x + w, y + h, flat_z, u1, v1, bottom, 0}};
    emit(v, 4, wave);
}

static void
box1(float x, float y, float w, float h, uint32_t c) {
    box2(x, y, w, h, c, c);
}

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
cam_orbit(float dist, float yaw, float pitch) {
    const float sy = sinf(yaw), cy = cosf(yaw), sp = sinf(pitch), cp = cosf(pitch);
    cam.eye = (v3){sy * cp * dist, -sp * dist, -cy * cp * dist};
    cam.right = (v3){cy, 0, sy};
    cam.down = (v3){sy * sp, cp, -cy * sp};
    cam.ahead = (v3){-sy * cp, sp, cy * cp};
    cam.roll_c = 1, cam.roll_s = 0;
}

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

/* A box: centre, two of its directions (the third follows), half sizes. The sides that face away are left out, the others get the light
 * of a lamp over the left shoulder. */
static void
box3(v3 c, v3 ax, v3 ay, float hx, float hy, float hz, uint32_t col) {
    static const uint8_t side[6][4] = {{0, 1, 2, 3}, {6, 7, 4, 5}, {0, 4, 1, 5}, {3, 7, 2, 6}, {0, 2, 4, 6}, {1, 5, 3, 7}}; /* strips */
    static const float light[6] = {0.8f, 0.5f, 1.0f, 0.4f, 0.72f, 0.6f};
    const v3 az = {ax.y * ay.z - ax.z * ay.y, ax.z * ay.x - ax.x * ay.z, ax.x * ay.y - ax.y * ay.x};
    bscene_vtx p[8];
    const float off = (float)(++boxes & 31) * 0.37f;
    for (int i = 0; i < 8; i++) {
        const float x = i & 1 ? hx : -hx, y = i & 2 ? hy : -hy, z = i & 4 ? hz : -hz;
        const v3 q = {c.x + x * ax.x + y * ay.x + z * az.x, c.y + x * ax.y + y * ay.y + z * az.y, c.z + x * ax.z + y * ay.z + z * az.z};
        if (!project(q, &p[i])) {
            return;
        }
    }
    if (!on_screen(p, 8)) {
        return;
    }
    /* the short side of a box shows a fifth of the picture, longer ones more */
    const float least = hx < hy ? (hx < hz ? hx : hz) : (hy < hz ? hy : hz), k = 0.22f / least;
    const float sx = clampf(hx * k, 0, 1.4f), sy = clampf(hy * k, 0, 1.4f), sz = clampf(hz * k, 0, 1.4f);
    for (int s = 0; s < 6; s++) {
        const float su = s < 2 ? sx : s < 4 ? sz : sy, sv = s < 2 ? sy : s < 4 ? sx : sz;
        bscene_vtx v[4];
        for (int i = 0; i < 4; i++) {
            v[i] = p[side[s][i]];
            v[i].u = off + drift_u + (i & 1 ? su : 0), v[i].v = off * 1.7f + (float)s * 0.4f + (i >> 1 ? sv : 0);
        }
        const float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
        if (area <= 0) {
            continue;
        }
        v[0].argb = v[1].argb = v[2].argb = v[3].argb = dimmed(col, light[s]);
        emit(v, 4, wave);
    }
}

/* A net of points, `w` in a row, with the picture over it: `du` of it from one point to the next. Points behind the eye cut it. */
#define NET_W 101
static bscene_vtx net_row[2][NET_W];
static int net_which, net_w;
static float net_du;
static void
net_begin(int w, float du) {
    net_du = du;
    net_w = w;
    net_which = -1;
}
/* The next row; colours per point, `v` where in the picture it is. The strip between it and the row before is drawn. */
static void
net_add(const v3* p, const uint32_t* col, float v) {
    const int first = net_which < 0;
    const int now = first ? 0 : 1 - net_which;
    bscene_vtx* a = net_row[1 - now];
    bscene_vtx* b = net_row[now];
    for (int i = 0; i < net_w; i++) {
        project(p[i], &b[i]);
        b[i].argb = col[i];
        b[i].u = (float)i * net_du, b[i].v = v;
    }
    net_which = now;
    if (first) {
        return;
    }
    static bscene_vtx s[2 * NET_W];
    int n = 0;
    for (int i = 0; i <= net_w; i++) {
        if (i < net_w && a[i].invw > 0 && b[i].invw > 0) {
            s[n++] = a[i];
            s[n++] = b[i];
        } else {
            if (n >= 4 && on_screen(s, n)) {
                emit(s, n, wave);
            }
            n = 0;
        }
    }
}

/* ---- the flat ones ------------------------------------------------------------------------------------------------------ */

static void
classic_draw(int peaks) {
    const float w = 560.0f / (float)mu.n;
    for (int i = 0; i < mu.n; i++) {
        const float l = mu.soft[i], h = 4.0f + l * 330.0f, x = 40.0f + (float)i * w;
        box2(x, 440.0f - h, w - 3.0f, h, heat(l, 0.9f), rgba(0.1f, 0.8f, 0.25f, 0.9f));
        if (peaks) {
            const float y = 432.0f - mu.pk[i] * mu.pk[i] * 330.0f;
            box1(x, y, w - 3.0f, 3.0f, 0xE6FFFFFFu);
        }
    }
}
static void d_classic(void) { classic_draw(1); }
static void d_bars(void) { classic_draw(0); }

static void
d_mirror(void) {
    const float w = 560.0f / (float)mu.n;
    for (int i = 0; i < mu.n; i++) {
        const float h = 2.0f + mu.soft[i] * 190.0f, x = 40.0f + (float)i * w;
        const uint32_t c = hue((float)i / (float)mu.n * 0.8f, 0.9f), e = with_alpha(c, 0.25f);
        box2(x, 240.0f - h, w - 3.0f, h, e, c);
        box2(x, 240.0f, w - 3.0f, h, c, e);
    }
}

/* A line of points as a band `half` pixels to both sides, soft at the edges. */
static void
line2(const float* x, const float* y, int n, float half, const uint32_t* c) {
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    static bscene_vtx v[2 * 100];
    flat_z += 2e-6f;
    for (int side = 0; side < 2; side++) {
        for (int i = 0; i < n; i++) {
            v[2 * i] = (bscene_vtx){x[i], y[i], flat_z, 0, 0, c[i], 0};
            v[2 * i + 1] = (bscene_vtx){x[i], y[i] + (side ? half : -half), flat_z, 0, 0, with_alpha(c[i], 0), 0};
        }
        emit(v, 2 * n, none);
    }
}

static void
d_scope(void) {
    float x[96], y[96];
    uint32_t c[96];
    box1(0, 239, 640, 2, rgba(0.2f, 1, 0.4f, 0.35f));
    for (int i = 0; i < 96; i++) {
        x[i] = (float)i * (640.0f / 95.0f);
        y[i] = 240.0f + mu.pcm[i] * 210.0f;
        c[i] = rgba(0.2f, 1, 0.4f, 0.55f);
    }
    line2(x, y, 96, 16, c);
    for (int i = 0; i < 96; i++) {
        c[i] = rgba(0.75f, 1, 0.8f, 1);
    }
    line2(x, y, 96, 3.5f, c);
}

static void
d_line(void) {
    enum { STEP = 4, N = 23 * STEP + 1 };
    float x[N], y[N];
    uint32_t c[N];
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    static bscene_vtx v[2 * N];
    flat_z += 2e-6f;
    for (int k = 0; k < N; k++) {
        const int i = k / STEP < 22 ? k / STEP : 22;
        const float f = (float)(k - i * STEP) / STEP, s = f * f * (3.0f - 2.0f * f);
        x[k] = 20.0f + (float)k * (600.0f / (N - 1));
        y[k] = 430.0f - (mu.soft[i] + (mu.soft[i + 1] - mu.soft[i]) * s) * 330.0f;
        c[k] = hue(0.55f + x[k] * (0.4f / 640.0f), 1);
        v[2 * k] = (bscene_vtx){x[k], y[k], flat_z, 0, 0, with_alpha(c[k], 0.35f), 0};
        v[2 * k + 1] = (bscene_vtx){x[k], 430.0f, flat_z, 0, 0, with_alpha(c[k], 0), 0};
    }
    emit(v, 2 * N, none);
    line2(x, y, N, 12, c);
    line2(x, y, N, 3, c);
}

static struct {
    float r, a, h;
} ring[6];
static int ring_n;
static void
ring_step(void) {
    if (mu.beat && ring_n < 6) {
        ring[ring_n].r = 20, ring[ring_n].a = 0.95f, ring[ring_n++].h = mu.t * 0.07f;
    }
    for (int i = 0; i < ring_n;) {
        ring[i].r += 260.0f * mu.dt;
        ring[i].a -= 0.55f * mu.dt;
        if (ring[i].a <= 0) {
            ring[i] = ring[--ring_n];
        } else {
            i++;
        }
    }
}
static void
circle2(float cx, float cy, float r, float half, uint32_t c) {
    static float cs[41], sn[41];
    if (cs[0] == 0) {
        round_table(cs, sn, 40);
    }
    bscene_vtx v[82];
    flat_z += 2e-6f;
    for (int i = 0; i < 41; i++) {
        v[2 * i] = (bscene_vtx){cx + cs[i] * (r - half), cy + sn[i] * (r - half), flat_z, 0, 0, c, 0};
        v[2 * i].u = v[2 * i].x * FLAT_UV + drift_u, v[2 * i].v = v[2 * i].y * FLAT_UV + drift_v;
        v[2 * i + 1] = (bscene_vtx){cx + cs[i] * (r + half), cy + sn[i] * (r + half), flat_z, 0, 0, c, 0};
        v[2 * i + 1].u = v[2 * i + 1].x * FLAT_UV + drift_u, v[2 * i + 1].v = v[2 * i + 1].y * FLAT_UV + drift_v;
    }
    emit(v, 82, wave);
}
static void
d_beat_rings(void) {
    for (int i = 0; i < ring_n; i++) {
        circle2(320, 240, ring[i].r, 10, hue(ring[i].h, ring[i].a * 0.35f));
        circle2(320, 240, ring[i].r, 3, hue(ring[i].h, ring[i].a));
    }
    const float core = 10.0f + mu.soft_loud * 60.0f;
    circle2(320, 240, core * 0.5f, core * 0.5f, rgba(1, 1, 1, 0.3f + mu.soft_loud * 0.5f));
}

static void
d_edges(void) {
    const float w = 640.0f / (float)mu.n;
    for (int i = 0; i < mu.n; i++) {
        const float h = 3.0f + mu.soft[i] * 150.0f;
        const uint32_t c = hue(0.5f + (float)i / (float)mu.n * 0.3f, 0.85f), e = with_alpha(c, 0.1f);
        box2((float)i * w, 0, w - 2.0f, h, c, e);
        box2(640.0f - (float)(i + 1) * w, 480.0f - h, w - 2.0f, h, e, c);
    }
}

static void
d_leds(void) {
    const float w = 560.0f / (float)mu.n;
    for (int i = 0; i < mu.n; i++) {
        const float x = 40.0f + (float)i * w;
        const int lit = (int)(mu.soft[i] * 14.0f + 0.5f), p = (int)(mu.pk[i] * mu.pk[i] * 14.0f + 0.5f);
        for (int s = 1; s <= 14; s++) {
            const uint32_t c = s > 12 ? rgba(1, 0.15f, 0.1f, 0.95f) : s > 9 ? rgba(1, 0.9f, 0.1f, 0.95f) : rgba(0.2f, 0.95f, 0.3f, 0.95f);
            box1(x, 440.0f - (float)s * 27.0f, w - 4.0f, 23.0f, s <= lit ? c : s == p ? 0x90FFFFFFu : with_alpha(c, 0.1f));
        }
    }
}

static void
d_middle(void) {
    const float w = 300.0f / (float)mu.n;
    for (int i = 0; i < mu.n; i++) {
        const float h = 4.0f + mu.soft[i] * 340.0f, d = (float)i * w;
        const uint32_t c = hue(0.55f + (float)i / (float)mu.n * 0.45f, 0.9f), e = with_alpha(c, 0.3f);
        box2(320.0f + d, 440.0f - h, w - 2.0f, h, c, e);
        box2(320.0f - d - w, 440.0f - h, w - 2.0f, h, c, e);
    }
}

static void
d_wave(void) {
    for (int i = 0; i < 80; i++) {
        const float s = mu.pcm[i], h = fabsf(s) * 220.0f + 2.0f;
        const uint32_t c = hue(0.5f + fabsf(s) * 0.5f, 0.85f);
        box2((float)i * 8.0f, s > 0 ? 240.0f : 240.0f - h, 7.0f, h, s > 0 ? c : with_alpha(c, 0.4f), s > 0 ? with_alpha(c, 0.4f) : c);
    }
}

static float vu[2];
static void
meters_step(void) {
    for (int k = 0; k < 2; k++) {
        float s = 0;
        for (int i = 0; i < 8; i++) {
            s += mu.soft[k * 8 + i];
        }
        s *= 1.0f / 6.0f;
        vu[k] = clampf(s > vu[k] - 0.3f * mu.dt ? s : vu[k] - 0.3f * mu.dt, 0, 1);
    }
}
static void
d_meters(void) {
    for (int k = 0; k < 2; k++) {
        const float y = 180.0f + (float)k * 80.0f;
        float s = 0;
        for (int i = 0; i < 8; i++) {
            s += mu.soft[k * 8 + i];
        }
        const int lit = (int)(clampf(s * (1.0f / 6.0f), 0, 1) * 30.0f + 0.5f), p = (int)(vu[k] * 29.0f);
        box1(60, y - 6, 520, 62, 0x90000000u);
        for (int i = 0; i < 30; i++) {
            box1(66.0f + (float)i * 17.0f, y, 13, 50, i == p ? 0xF0FFFFFFu : i < lit ? heat((float)i / 29.0f, 0.95f) : 0x60404040u);
        }
    }
}

static void
d_orbit(void) {
    for (int i = 0; i < mu.n; i++) {
        const float l = mu.soft[i], a = mu.t * 0.35f + (float)i * (2.0f * PI / (float)mu.n), r = 90.0f + l * 140.0f, z = 6.0f + l * 28.0f;
        const float c = cosf(a), s = sinf(a);
        const uint32_t col = hue((float)i / (float)mu.n, 0.9f);
        box1(320.0f + c * r * 0.6f - z * 0.25f, 240.0f + s * r * 0.5f - z * 0.25f, z * 0.5f, z * 0.5f, with_alpha(col, 0.45f));
        box1(320.0f + c * r * 1.2f - z * 0.5f, 240.0f + s * r - z * 0.5f, z, z, col);
    }
}

static void
d_frames(void) {
    for (int i = 0; i < mu.n; i++) {
        const float l = mu.soft[i], w = 30.0f + (float)i * 34.0f + l * 40.0f, h = w * 0.72f, t = 3.0f + l * 10.0f;
        const uint32_t c = hue((float)i / (float)mu.n * 0.7f + mu.t * 0.05f, 0.3f + l * 0.7f);
        box1(320.0f - w, 240.0f - h, 2.0f * w, t, c);
        box1(320.0f - w, 240.0f + h - t, 2.0f * w, t, c);
        box1(320.0f - w, 240.0f - h + t, t, 2.0f * (h - t), c);
        box1(320.0f + w - t, 240.0f - h + t, t, 2.0f * (h - t), c);
    }
}

/* Rows of what was heard, for the ones that let it run away; row 0 is now. */
#define HIST_ROWS 60
#define HIST_COLS 40
static float hist[HIST_ROWS][HIST_COLS];
static float hist_clock;
static void
hist_step(int rows, float every) {
    hist_clock += mu.dt;
    if (hist_clock >= every) {
        hist_clock = hist_clock > 2.0f * every ? 0 : hist_clock - every;
        memmove(hist[1], hist[0], sizeof(hist[0]) * (size_t)(rows - 1));
    }
}

static void
skyline_step(void) {
    hist_step(6, 0.1f);
    memcpy(hist[0], mu.soft, sizeof(float) * 16);
}
static void
d_skyline(void) {
    for (int k = 5; k >= 0; k--) {
        const float s = 1.0f - (float)k * 0.11f, w = 520.0f * s / 16.0f, x = 320.0f - 260.0f * s, y = 430.0f - (float)k * 44.0f;
        const uint32_t c = hue(0.35f + (float)k * 0.07f, 1.0f - (float)k * 0.14f);
        for (int i = 0; i < 16; i++) {
            const float h = 3.0f + hist[k][i] * 170.0f * s;
            box2(x + (float)i * w, y - h, w - 2.0f, h, c, dimmed(c, 0.4f));
        }
    }
}

static struct {
    float c, s, d, speed;
} star2[60];
static void
stars_step(void) {
    for (int i = 0; i < 60; i++) {
        star2[i].d += star2[i].speed * (1.5f + mu.soft_loud * 16.0f) * mu.dt * 30.0f;
        if (star2[i].d > 420.0f || star2[i].speed == 0) {
            const float a = rnd() * 2.0f * PI;
            star2[i].c = cosf(a), star2[i].s = sinf(a);
            star2[i].d = star2[i].speed == 0 ? rnd() * 300.0f : 8.0f + rnd() * 30.0f;
            star2[i].speed = 0.5f + rnd();
        }
    }
}
static void
d_stars(void) {
    for (int i = 0; i < 60; i++) {
        const float d = star2[i].d, z = 2.0f + d * (1.0f / 60.0f);
        box1(320.0f + star2[i].c * d, 240.0f + star2[i].s * d * 0.8f, z, z, rgba(1, 1, 1, 0.35f + d * 0.002f));
    }
    const float c = 14.0f + mu.bass * mu.bass * 70.0f;
    circle2(320, 240, c * 0.35f, c * 0.35f, rgba(0.6f, 0.8f, 1, 0.6f));
}

static void
d_tiles(void) {
    for (int i = 0; i < 12; i++) {
        for (int k = 0; k < 6; k++) {
            const float a = (mu.soft[i] - ((float)k + 0.5f) / 6.0f) * 3.0f + 0.35f;
            if (a > 0.06f) {
                box1((float)i * (640.0f / 12.0f) + 2.0f, 480.0f - (float)(k + 1) * 80.0f + 2.0f, 640.0f / 12.0f - 4.0f, 76,
                     hue(0.6f - (float)k * 0.09f + mu.t * 0.03f, a > 0.9f ? 0.9f : a));
            }
        }
    }
}

static void
d_dots(void) {
    const float w = 560.0f / (float)mu.n;
    for (int i = 0; i < mu.n; i++) {
        const float x = 40.0f + ((float)i + 0.5f) * w, y = 430.0f - mu.soft[i] * 340.0f, p = 430.0f - mu.pk[i] * mu.pk[i] * 340.0f;
        const uint32_t c = hue((float)i / (float)mu.n * 0.8f, 1);
        box2(x - 2, y, 4, 430.0f - y, with_alpha(c, 0.6f), with_alpha(c, 0.1f));
        box1(x - 7, y - 7, 14, 14, c);
        box1(x - 4, p - 4, 8, 8, 0x99FFFFFFu);
    }
}

static void
d_blocks(void) {
    for (int k = 0; k < 3; k++) {
        const float s = (mu.soft[k * 4] + mu.soft[k * 4 + 1] + mu.soft[k * 4 + 2] + mu.soft[k * 4 + 3]) * 0.25f, z = 60.0f + s * 150.0f, x = 140.0f + (float)k * 180.0f;
        const uint32_t c = hue(0.02f + (float)k * 0.3f, 0.3f + s * 0.6f);
        box1(x - z * 0.5f, 240.0f - z * 0.5f, z, z, c);
        box1(x - z * 0.25f, 240.0f - z * 0.25f, z * 0.5f, z * 0.5f, with_alpha(c, 0.9f));
    }
}

/* ---- the 3D ones -------------------------------------------------------------------------------------------------------- */

static float spin, pace; /* the angle and speed most of them turn by */
static const v3 up = {0, 1, 0};

static void
turn_by(float rest, float with_loud, float kick) {
    pace = pace * 0.95f + (rest + mu.loud * with_loud) * 0.05f + (mu.beat ? kick : 0);
    spin = turn(spin + mu.dt * pace);
}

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

/* Tunnel: each ring of the tube is the music of when it was made. */
#define TU_R 28
#define TU_N 16
static float travel, phase, roll;
static int rows; /* gone by, for the picture to come along with them */
static void
tunnel_step(void) {
    pace = pace * 0.92f + (1.4f + mu.loud * 4.0f) * 0.08f + (mu.beat ? 1.2f : 0);
    travel += mu.dt * pace;
    travel = travel > 1140.0f ? travel - 1140.0f : travel; /* about where the curves below repeat */
    phase += mu.dt * pace;
    while (phase >= 0.3f) {
        phase -= 0.3f;
        rows = (rows + 1) & 31;
        memmove(hist[0], hist[1], sizeof(hist[0]) * (TU_R - 1));
        for (int i = 0; i < TU_N; i++) {
            hist[TU_R - 1][i] = mu.lv[i < TU_N / 2 ? i : TU_N - 1 - i];
        }
    }
    roll = turn(roll + mu.dt * (0.15f + mu.loud * 0.6f));
}
static v3
tube(float z) {
    return (v3){sinf(z * 0.33f) * 0.55f + sinf(z * 0.11f) * 0.4f, cosf(z * 0.27f) * 0.38f, 0};
}
static void
d_tunnel(void) {
    static float cs[TU_N + 1], sn[TU_N + 1];
    v3 p[TU_N + 1];
    uint32_t c[TU_N + 1];
    if (cs[0] == 0) {
        round_table(cs, sn, TU_N);
    }
    cam_look((v3){0, 0, 0}, (v3){0, 0, 1});
    cam_roll(roll);
    const v3 here = tube(travel);
    const uint32_t end = hsv(mu.t * 0.025f + 0.30f, 0.85f, 0.09f, 1);
    const int thin = out_alpha;
    net_begin(TU_N + 1, 4.0f / TU_N);
    for (int k = 0; k < TU_R; k++) {
        const float z = 0.6f + (float)k * 0.3f - phase;
        const v3 m = tube(travel + z);
        out_alpha = thin;
        for (int i = 0; i <= TU_N; i++) {
            const float l = hist[k][i % TU_N], r = 0.62f + l * 0.4f;
            p[i] = (v3){m.x - here.x + cs[i] * r, m.y - here.y + sn[i] * r, z};
            c[i] = mix(hsv(mu.t * 0.025f + l * 0.35f + (float)k * 0.012f, 0.8f - l * 0.3f, 0.30f + l * 0.70f + mu.glow * 0.25f, 1), end, deep(z));
            c[i] = with_alpha(c[i], own_alpha(deep(z)));
        }
        out_alpha = 256; /* the corners have it already */
        net_add(p, c, (float)(k + rows) * 0.25f);
    }
    out_alpha = thin;
    tube_end(net_row[net_which], TU_N, dimmed(end, DEEP_PICTURE));
}

/* City: the front row is now, each row behind it a moment earlier. */
static void
city_step(void) {
    hist_step(8, 0.09f);
    for (int i = 0; i < 8; i++) {
        hist[0][i] = mu.lv[i * 2] > mu.lv[i * 2 + 1] ? mu.lv[i * 2] : mu.lv[i * 2 + 1];
    }
    turn_by(0.12f, 0.5f, 0);
}
static void
d_city(void) {
    cam_orbit(2.9f, spin, 0.48f + sinf(mu.t * 0.21f) * 0.1f);
    for (int r = 0; r < 8; r++) {
        for (int i = 0; i < 8; i++) {
            const float l = hist[r][i], h = 0.03f + l * l * 1.1f;
            const uint32_t c = hsv(0.36f - l * 0.36f + mu.t * 0.008f, 0.8f, (0.5f + l * 0.5f + mu.glow * 0.15f) * (1.0f - (float)r * 0.075f), 0.94f);
            box3((v3){((float)i - 3.5f) * 0.25f, 0.35f - h * 0.5f, ((float)r - 3.5f) * 0.25f}, (v3){1, 0, 0}, up, 0.095f, h * 0.5f, 0.095f, c);
        }
    }
}

/* Halo: bars out of a ring, the marks inside it. */
static void halo_step(void) { turn_by(0.15f, 0.9f, 0.25f); }
static void
d_halo(void) {
    cam_orbit(2.5f - mu.bass * 0.25f, sinf(mu.t * 0.31f) * 0.55f, sinf(mu.t * 0.23f) * 0.4f);
    cam_roll(spin);
    const v3 z = {0, 0, 1};
    for (int i = 0; i < 48; i++) {
        const int b = i < 24 ? i : 47 - i;
        const float a = (float)i * (2.0f * PI / 48.0f) + PI * 0.5f, l = mu.lv[b], p = mu.pk[b], len = 0.04f + l * l * 0.7f;
        const v3 d = {cosf(a), sinf(a), 0};
        const float m = 0.55f + len * 0.5f, k = 0.5f - p * 0.3f;
        box3((v3){d.x * m, d.y * m, 0}, d, z, len * 0.5f, 0.035f, 0.032f, hsv(mu.t * 0.04f + (float)b * 0.025f, 0.8f - l * 0.3f, 0.35f + l * 0.6f + mu.glow * 0.2f, 0.92f));
        box3((v3){d.x * k, d.y * k, 0}, d, z, 0.025f, 0.02f, 0.02f, hsv(0.15f, 0.2f, 0.4f + p * 0.6f, 0.9f));
    }
}

/* Lit nets: the colour of a point by the slope of the net around it. */
static v3
sub(v3 a, v3 b) {
    return (v3){a.x - b.x, a.y - b.y, a.z - b.z};
}
static float
lamp(v3 a, v3 b, v3 light) { /* the light on the plane of a and b, 0..1 */
    const v3 n = {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    const float q = n.x * n.x + n.y * n.y + n.z * n.z, d = n.x * light.x + n.y * light.y + n.z * light.z;
    return d > 0 && q > 1e-12f ? d * (1.0f / sqrtf(q)) : 0;
}

/* Pulse: a planet; the bass swells it, spikes rise with the higher notes towards the poles. */
#define PU_LAT 14
#define PU_LON 24
static void pulse_step(void) { turn_by(0.2f, 0.8f, 0); }
static void
d_pulse(void) {
    static v3 p[PU_LAT + 1][PU_LON + 1];
    static float cs[PU_LON + 1], sn[PU_LON + 1];
    if (cs[0] == 0) {
        round_table(cs, sn, PU_LON);
    }
    for (int j = 0; j <= PU_LAT; j++) {
        const float l = mu.lv[(j < PU_LAT / 2 ? PU_LAT / 2 - j : j - PU_LAT / 2) * 15 / (PU_LAT / 2)], s = sinf((float)j * (PI / PU_LAT)), y = -cosf((float)j * (PI / PU_LAT));
        for (int i = 0; i <= PU_LON; i++) {
            float r = 0.68f + mu.bass * 0.18f + mu.glow * 0.08f;
            r += l * (i & j & 1 ? 0.42f : 0.1f); /* each spike stands alone: next to each other they would make walls along the strips' diagonals */
            p[j][i] = (v3){s * cs[i] * r, y * r, s * sn[i] * r};
        }
    }
    cam_orbit(2.6f, spin, 0.25f + sinf(mu.t * 0.17f) * 0.25f);
    const v3 light = {-0.45f, -0.7f, -0.55f};
    net_begin(PU_LON + 1, 4.0f / PU_LON);
    for (int j = 0; j <= PU_LAT; j++) {
        uint32_t c[PU_LON + 1];
        for (int i = 0; i <= PU_LON; i++) {
            const int i1 = i < PU_LON ? i + 1 : 1, j1 = j < PU_LAT ? j + 1 : j, j0 = j1 - 1;
            const v3* q = &p[j][i];
            const float h = q->x * q->x + q->y * q->y + q->z * q->z;
            c[i] = hsv(mu.t * 0.02f + h * 0.18f, 0.7f, 0.22f + 0.78f * lamp(sub(p[j1][i], p[j0][i]), sub(p[j][i1], *q), light), 0.95f);
        }
        net_add(p[j], c, (float)j * (2.0f / PU_LAT) + drift_v);
    }
}

/* Ridges: rows of mountains that roll away, bright along the crest. */
static void
ridges_step(void) {
    hist_step(14, 0.07f);
    for (int i = 0; i <= 24; i++) {
        const int d = i < 12 ? 12 - i : i - 12;
        const float l = mu.lv[d * 15 / 12];
        hist[0][i] = l * l * (0.45f + (1.0f - (float)d / 14.0f) * 0.75f);
    }
}
static void
d_ridges(void) {
    cam_orbit(2.3f, sinf(mu.t * 0.11f) * 0.3f, 0.42f + sinf(mu.t * 0.07f) * 0.1f);
    for (int r = 13; r >= 0; r--) {
        v3 lo[25], hi[25], crest[25];
        uint32_t dark[25], mid[25], glow[25];
        const float fade = 1.0f - (float)r * 0.053f;
        const uint32_t c = hsv(0.55f + mu.t * 0.015f + (float)r * 0.02f, 0.65f, (0.75f + mu.glow * 0.25f) * fade, 1);
        for (int i = 0; i <= 24; i++) {
            const float x = ((float)i - 12.0f) * 0.108f, y = 0.1f - hist[r][i] * 0.85f;
            lo[i] = (v3){x, 0.12f, (float)r * 0.17f - 1.07f};
            hi[i] = (v3){x, y, lo[i].z};
            crest[i] = (v3){x, y - 0.02f, lo[i].z};
            dark[i] = dimmed(c, 0.15f), mid[i] = dimmed(c, 0.55f), glow[i] = c;
        }
        const float v = (float)r * 0.37f + drift_v;
        net_begin(25, 0.17f);
        net_add(lo, dark, v);
        net_add(hi, mid, v + 0.6f);
        net_add(crest, glow, v + 0.62f);
    }
}

/* Helix: each rung is a band; the two halves meet when it is loud. */
static void helix_step(void) { turn_by(0.5f, 2.2f, 0.4f); }
static void
d_helix(void) {
    cam_orbit(2.4f, sinf(mu.t * 0.19f) * 0.6f, 0.15f + sinf(mu.t * 0.13f) * 0.15f);
    cam_roll(0.45f);
    for (int k = 0; k < 20; k++) {
        const float a = (float)k * 0.42f + spin, y = ((float)k - 9.5f) * 0.1f, l = mu.lv[k];
        for (int side = 0; side < 2; side++) {
            const float g = side ? -1.0f : 1.0f, len = 0.04f + l * 0.42f, m = 0.48f - len * 0.5f;
            const v3 d = {cosf(a) * g, 0, sinf(a) * g};
            box3((v3){d.x * 0.55f, y, d.z * 0.55f}, d, up, 0.07f, 0.05f, 0.07f, hsv(0.52f + mu.t * 0.01f, 0.45f, 0.75f + mu.glow * 0.25f, 0.96f));
            box3((v3){d.x * m, y, d.z * m}, d, up, len * 0.5f, 0.035f, 0.04f, hsv(mu.t * 0.03f + (float)k * 0.025f, 0.85f - l * 0.3f, 0.5f + l * 0.5f, 0.95f));
        }
    }
}

/* Landscape: the spectrum as a field that flows by, turning slowly, lit from the side. */
#define LA_W 40
#define LA_H 48
static void
land_step(void) {
    static float carry;
    carry += mu.dt * 30.0f;
    for (; carry >= 1.0f; carry -= 1.0f) {
        rows = (rows + 1) & 31;
        memmove(hist[1], hist[0], sizeof(hist[0]) * (LA_H - 1));
        for (int i = 0; i < LA_W; i++) {
            hist[0][i] = mu.soft[i] * 0.21f + hist[1][i] * 0.3f;
        }
    }
    carry = carry > 1.0f ? 0 : carry;
    spin = turn(spin + mu.dt * 0.13f);
}
static void
d_land(void) {
    cam_orbit(1.05f, spin, 0.42f);
    const v3 light = {0.75f, -0.55f, 0.35f};
    static v3 p[2][LA_W];
    uint32_t c[LA_W];
    net_begin(LA_W, 0.07f);
    for (int j = 0; j < LA_H; j++) {
        const int j1 = j + 1 < LA_H ? j + 1 : j;
        for (int i = 0; i < LA_W; i++) {
            const int i1 = i + 1 < LA_W ? i + 1 : i;
            const float h = hist[j][i], dx = (hist[j][i1] - h) * LA_W, dz = (hist[j1][i] - h) * LA_H;
            p[0][i] = (v3){((float)i - LA_W * 0.5f) * (1.0f / LA_W), 0.08f - h, (0.5f - (float)j / LA_H)};
            const float n = 1.0f / sqrtf(dx * dx + dz * dz + 1.0f);
            float d = (-dx * light.x - light.y + dz * light.z) * n;
            d = clampf(d, 0, 1);
            c[i] = rgba(0.95f - d * 0.8f + h * 2.0f, 0.25f + d * 0.55f + h * 1.4f, 0.15f + d * 0.85f, 0.96f);
        }
        net_add(p[0], c, (float)(j - rows) * 0.0625f);
    }
}

/* Pipe: a tube that the wave, the spectrum or the beats run through; another shape and colour as the music goes. */
#define PI_W 100
#define PI_N 8
static int pipe_mode;
static float pipe_next, pipe_flash, wave_tap[2][PI_W], pipe_smooth[PI_W];
static void
pipe_step(void) {
    pipe_next -= mu.dt;
    if ((mu.beat && !(mu.beats & 15)) || pipe_next < 0) {
        pipe_mode = (pipe_mode + 1 + (int)(rnd() * 3.0f)) & 3;
        pipe_next = 12;
    }
    pipe_flash = mu.beat && !(mu.beats & 3) ? 1 : pipe_flash * (1.0f - clampf(3.5f * mu.dt, 0, 1));
    const float k = clampf(15.0f * mu.dt, 0, 1);
    for (int i = 0; i < PI_W; i++) {
        pipe_smooth[i] += (mu.pcm[i] - pipe_smooth[i]) * k;
    }
    /* the beat runs from one end, the high notes from the other */
    static float carry;
    float high = 0;
    for (int i = 60; i < 80; i++) {
        high = mu.lv[i] > high ? mu.lv[i] : high;
    }
    for (carry += mu.dt * 60.0f; carry >= 1.0f; carry -= 1.0f) {
        for (int j = 0; j < 2; j++) {
            for (int i = PI_W - 1; i > 0; i--) {
                wave_tap[j][i] = wave_tap[j][i - 1] * 0.81f + wave_tap[j][i] * 0.185f;
            }
        }
        wave_tap[0][0] = mu.glow > 0.9f ? 1.0f : wave_tap[0][0] * 0.4f;
        wave_tap[1][0] = high > 0.7f ? high : wave_tap[1][0] * 0.4f;
    }
    turn_by(0.35f, 0.6f, mu.beats & 1 ? 0.2f : 0);
}
static void
d_pipe(void) {
    static float cs[PI_N + 1], sn[PI_N + 1];
    if (cs[0] == 0) {
        round_table(cs, sn, PI_N);
    }
    cam_orbit(2.0f, spin, 0.4f + sinf(mu.t * 0.5f) * 0.22f);
    cam_roll(sinf(mu.t * 0.2f) * 0.3f);
    net_begin(PI_N + 1, 2.0f / PI_N);
    for (int j = 0; j < PI_W; j++) {
        v3 p[PI_N + 1];
        uint32_t c[PI_N + 1];
        const float s = pipe_smooth[j], q = sqrtf(fabsf(s));
        float ry = 0.05f, rz = 0.05f, oy = 0, oz = 0, l = q;
        switch (pipe_mode) {
            case 0: break; /* below: up and down apart */
            case 1: rz = 0.05f + q * 0.23f, ry = 0.05f + q * 0.115f, oy = cosf(mu.t * 7.0f + (float)j * 0.083f) * 0.07f, oz = (s < 0 ? -0.5f : 0.5f) * rz; break;
            case 2: l = mu.lv[j] * mu.lv[j], ry = rz = 0.05f + l * 0.23f; break;
            default: {
                const float a = wave_tap[0][j], b = wave_tap[1][PI_W - 1 - j];
                l = a > b ? a + b * 0.3f : b + a * 0.3f;
                ry = rz = 0.05f + l * 0.2f;
                break;
            }
        }
        for (int i = 0; i <= PI_N; i++) {
            float y = ry, z = rz;
            if (pipe_mode == 0) {
                y = z = 0.05f + ((sn[i] < 0) == (s > 0) ? q * 0.23f : 0);
            }
            const float py = cs[i] * y + oy, pz = sn[i] * z + oz;
            p[i] = (v3){((float)j - PI_W * 0.5f) * (2.0f / PI_W), pz, py};
            /* lit from the eye: brighter where the wall faces it */
            const float f = clampf(-(cs[i] * -cam.ahead.z + sn[i] * -cam.ahead.y) * 0.5f + 0.5f, 0, 1);
            c[i] = hsv(0.55f + mu.t * 0.012f + l * 0.45f, 0.85f - pipe_flash * 0.7f, 1.0f - 0.55f * f, 0.92f);
        }
        net_add(p, c, (float)j * 0.06f + drift_v);
    }
}

/* Objects: one of six shapes, near when it is loud, turning with the middle notes; a hard beat brings the next one. */
#define OB_U 40
#define OB_V 10
static int shape;
static float shape_age, near_by, flash, ang[3];
static struct {
    float a[3], d;
} ghost[3];
static void
objects_step(void) {
    static float ghost_clock;
    shape_age += mu.dt;
    if ((mu.beat && !(mu.beats & 7) && shape_age > 2.0f) || shape_age > 9.0f) {
        shape = (shape + 1 + (int)(rnd() * 5.0f)) % 6;
        shape_age = 0;
        flash = 1;
    }
    flash *= 1.0f - clampf(3.0f * mu.dt, 0, 1);
    const float goal = mu.loud * 0.8f + mu.glow * 0.4f;
    near_by += (goal - near_by) * clampf((goal > near_by ? 9.0f : 2.5f) * mu.dt, 0, 1);
    pace = pace * 0.95f + (0.3f + mu.lv[8] * 2.6f) * 0.05f * (mu.beats & 8 ? -1.0f : 1.0f);
    ang[0] = turn(ang[0] + mu.dt * pace), ang[1] = turn(ang[1] + mu.dt * pace * 0.91f), ang[2] = turn(ang[2] + mu.dt * pace * 0.93f);
    ghost_clock += mu.dt;
    if (ghost_clock > 0.066f) {
        ghost_clock = 0;
        ghost[2] = ghost[1], ghost[1] = ghost[0];
        memcpy(ghost[0].a, ang, sizeof(ang));
        ghost[0].d = near_by;
    }
}
static v3
surface(int s, int iu, int iv) {
    const float u = (float)(iu % OB_U) * (2.0f * PI / OB_U), v = (float)iv * (2.0f * PI / OB_V);
    const float lat = (float)iv * (PI / OB_V), sl = sinf(lat), cl = -cosf(lat);
    switch (s) {
        case 0: { /* ring */
            const float r = 0.72f + 0.26f * cosf(v);
            return (v3){r * cosf(u), 0.26f * sinf(v), r * sinf(u)};
        }
        case 1: { /* knot: a thin tube along a (2, 3) curve */
            const float r = 0.62f + 0.24f * cosf(3.0f * u) + 0.13f * cosf(v);
            return (v3){r * cosf(2.0f * u), 0.34f * sinf(3.0f * u) + 0.13f * sinf(v), r * sinf(2.0f * u)};
        }
        case 2: { /* star: five arms */
            const float r = 0.45f + 0.5f * powf(0.5f + 0.5f * cosf(5.0f * u), 2.0f);
            return (v3){r * sl * cosf(u), r * sl * sinf(u), cl * 0.28f};
        }
        case 3: { /* asteroid */
            const float r = 0.75f + 0.12f * sinf(3.0f * u + 1.0f) * sl + 0.1f * sinf(5.0f * u) * sl * sl + 0.09f * cosf(4.0f * lat);
            return (v3){r * sl * cosf(u), r * cl, r * sl * sinf(u)};
        }
        case 4: { /* cube with round edges */
            const float x = sl * cosf(u), z = sl * sinf(u), m = 0.85f / powf(x * x * x * x * x * x + cl * cl * cl * cl * cl * cl + z * z * z * z * z * z, 1.0f / 6.0f);
            return (v3){x * m, cl * m, z * m};
        }
        default: { /* shell: a tube that grows as it winds */
            const float g = (float)iu / OB_U, r = 0.05f + g * 0.6f, t = 0.03f + g * 0.32f, w = g * 13.0f;
            return (v3){(r + t * cosf(v)) * cosf(w), 0.45f - g * 0.7f + t * sinf(v), (r + t * cosf(v)) * sinf(w)};
        }
    }
}
static v3
rotated(v3 p, const float* s, const float* c) {
    v3 q = {p.x, p.y * c[0] - p.z * s[0], p.y * s[0] + p.z * c[0]};
    q = (v3){q.x * c[1] + q.z * s[1], q.y, q.z * c[1] - q.x * s[1]};
    return (v3){q.x * c[2] - q.y * s[2], q.x * s[2] + q.y * c[2], q.z};
}
static void
d_objects(void) {
    static v3 mesh[OB_U + 1][OB_V + 1];
    static int have = -1;
    if (have != shape) {
        for (int i = 0; i <= OB_U; i++) {
            for (int j = 0; j <= OB_V; j++) {
                mesh[i][j] = surface(shape, shape == 5 ? i : i % OB_U, j);
                if (shape == 5 && i == OB_U) { /* the shell does not close */
                    mesh[i][j] = mesh[i - 1][j];
                }
            }
        }
        have = shape;
    }
    const v3 light = {-0.4f, -0.6f, -0.7f};
    for (int g = 2; g >= -1; g--) { /* where it was a moment ago, thinner and thinner */
        const float* a = g < 0 ? ang : ghost[g].a;
        const float d = g < 0 ? near_by : ghost[g].d, s[3] = {sinf(a[0]), sinf(a[1]), sinf(a[2])}, c[3] = {cosf(a[0]), cosf(a[1]), cosf(a[2])};
        const float alpha = g < 0 ? 0.96f : 0.2f - (float)g * 0.05f;
        cam_look((v3){0, 0, -4.4f + d * 2.2f}, (v3){0, 0, 0});
        const int step = g < 0 ? 1 : 2;
        static v3 row[2][OB_V + 1];
        net_begin(OB_V + 1, 2.0f / OB_V);
        for (int i = 0; i <= OB_U; i += step) {
            uint32_t col[OB_V + 1];
            const int i1 = i < OB_U ? i + 1 : 1;
            for (int j = 0; j <= OB_V; j++) {
                row[0][j] = rotated(mesh[i][j], s, c);
            }
            for (int j = 0; j <= OB_V; j++) {
                const int j1 = j < OB_V ? j + 1 : j;
                float l = 0.7f;
                if (g < 0) {
                    const v3 e = rotated(sub(mesh[i1][j], mesh[i][j]), s, c), f = sub(row[0][j1], row[0][j1 - 1]);
                    l = lamp(f, e, light);
                    const float o = lamp(e, f, light); /* which way round differs between the shapes */
                    l = l > o ? l : o;
                }
                const float w = flash;
                col[j] = rgba(0.25f + l * 0.75f + w * 0.6f, 0.12f + l * 0.55f + w * 0.6f, 0.3f - l * 0.1f + w * 0.6f + mu.glow * 0.2f, alpha);
            }
            net_add(row[0], col, (float)i * (6.0f / OB_U) + drift_v);
        }
    }
}

/* Flight: a ship over rolling ground, rocks above, a swarm behind it. */
#define GR_W 9
#define GR_H 22
#define ROCKS 24
#define BEES 14
static float ground[GR_H][GR_W], ground_at, ground_phase;
static struct {
    v3 p;
    float spin, size;
} rock[ROCKS];
static struct {
    v3 p, m;
} bee[BEES];
static v3 ship, ship_move, eye;
static float fly_a, fly_b, rock_size[2];
static void
ground_row(int r) {
    for (int i = 0; i < GR_W; i++) {
        ground[r][i] = (sinf(ground_phase + (float)i * 0.75f) + 1.0f) * 0.22f + mu.lv[i] * mu.lv[i] * 0.45f;
    }
    ground_phase = turn(ground_phase + 0.4f);
}
static void
flight_step(void) {
    for (int i = 0; rock[ROCKS - 1].size == 0 && i < ROCKS; i++) {
        rock[i].p = (v3){rnd() * 12.0f - 6.0f, -1.2f - rnd() * 2.6f, rnd() * 14.0f}, rock[i].spin = rnd() * 6.0f, rock[i].size = 0.1f + rnd() * 0.12f;
    }
    if (eye.z == 0) {
        eye = (v3){0, -1, -2.2f};
        for (int r = 0; r < GR_H; r++) {
            ground_row(r);
        }
    }
    const float v = 3.5f + mu.loud * 4.0f + mu.glow * 2.0f;
    ground_at += v * mu.dt;
    while (ground_at >= 0.7f) {
        ground_at -= 0.7f;
        memmove(ground[0], ground[1], sizeof(ground[0]) * (GR_H - 1));
        ground_row(GR_H - 1);
        rows = (rows + 1) & 31;
    }
    rock_size[0] += ((mu.glow > 0.5f ? 2.0f : 1.0f) - rock_size[0]) * clampf(12.0f * mu.dt, 0, 1);
    rock_size[1] += (0.8f + mu.lv[12] * 1.2f - rock_size[1]) * clampf(12.0f * mu.dt, 0, 1);
    for (int i = 0; i < ROCKS; i++) {
        rock[i].p.z -= v * mu.dt;
        rock[i].spin = turn(rock[i].spin + mu.dt * (1.0f + rock[i].size * 9.0f));
        if (rock[i].p.z < -2.0f) {
            rock[i].p = (v3){rnd() * 12.0f - 6.0f, -1.2f - rnd() * 2.6f, rock[i].p.z + 15.0f};
        }
    }
    fly_a = turn(fly_a + mu.dt * 0.9f), fly_b = turn(fly_b + mu.dt * 0.48f);
    const v3 p = {sinf(fly_a) * 1.3f, -0.75f - (sinf(fly_b) + 1.0f) * 0.4f, 0};
    ship_move = (v3){(p.x - ship.x) / mu.dt, (p.y - ship.y) / mu.dt, 0};
    ship = p;
    const float k = clampf(7.0f * mu.dt, 0, 1);
    eye.x += (ship.x * 0.8f - eye.x) * k, eye.y += (ship.y - 0.5f - eye.y) * k;
    /* the first of the swarm goes for a point behind the ship, each other one for the one before it */
    v3 to = {ship.x + sinf(mu.t * 2.1f) * 0.6f, ship.y + cosf(mu.t * 1.7f) * 0.35f, -0.3f + sinf(mu.t * 1.3f) * 0.5f};
    for (int i = 0; i < BEES; i++) {
        /* followed without overshooting (a row of springs would fling its end away), each with a flutter of its own */
        const float near_it = clampf(11.0f * mu.dt, 0, 1), w = mu.t * 9.0f + (float)i * 2.4f, h = 0.10f + mu.bass * 0.10f;
        const v3 was = bee[i].p;
        bee[i].p.x += (to.x + sinf(w) * h - was.x) * near_it;
        bee[i].p.y += (to.y + cosf(w * 0.8f) * h - was.y) * near_it;
        bee[i].p.z += (to.z - 0.03f - was.z) * near_it;
        bee[i].m = sub(bee[i].p, was);
        to = bee[i].p;
    }
}
static void
tri3(v3 a, v3 b, v3 c, uint32_t col) {
    bscene_vtx v[3];
    if (project(a, &v[0]) & project(b, &v[1]) & project(c, &v[2]) && on_screen(v, 3)) {
        v[0].u = 0.5f, v[0].v = 0, v[1].u = 0, v[1].v = 1, v[2].u = 1, v[2].v = 1;
        v[0].argb = v[1].argb = v[2].argb = col;
        emit(v, 3, wave);
    }
}
static void
d_flight(void) {
    cam_look(eye, (v3){ship.x * 0.3f, ship.y * 0.6f, 3.0f});
    cam_roll(ship_move.x * -0.05f);
    net_begin(GR_W, 0.3f);
    for (int r = 0; r < GR_H; r++) {
        v3 p[GR_W];
        uint32_t c[GR_W];
        const float z = -2.6f + (float)r * 0.7f - ground_at, far_off = clampf(1.15f - z * 0.085f, 0, 1);
        for (int i = 0; i < GR_W; i++) {
            p[i] = (v3){((float)i - (GR_W - 1) * 0.5f) * 1.1f, 0.55f - ground[r][i], z};
            c[i] = hsv(0.3f + ground[r][i] * 0.45f + mu.t * 0.01f, 0.7f, (0.35f + ground[r][i] * 0.8f + mu.glow * 0.2f) * far_off, 0.98f);
        }
        net_add(p, c, (float)(r + rows) * 0.25f);
    }
    for (int i = 0; i < ROCKS; i++) {
        const float h = rock[i].size * rock_size[i & 1], f = clampf(1.15f - rock[i].p.z * 0.085f, 0, 1), s = sinf(rock[i].spin), c = cosf(rock[i].spin);
        box3(rock[i].p, (v3){c, s * 0.6f, s * 0.8f}, (v3){-s, c * 0.6f, c * 0.8f}, h, h, h, hsv(i & 1 ? 0.08f : 0.13f, 0.5f, 0.85f * f, 0.95f));
    }
    /* the ship: wings that bank with the turn, a body, a tail; flames with the bass */
    const float b = clampf(ship_move.x * 0.5f, -1, 1), n = clampf(ship_move.y * -0.4f, -0.5f, 0.5f), cb = cosf(b), sb = sinf(b);
#define AT(x_, y_, z_) (v3){ship.x + (x_) * cb - (y_) * sb, ship.y + (x_) * sb + (y_) * cb - (z_) * n, (z_)}
    const v3 nose = AT(0, 0, 0.62f), l = AT(-0.5f, 0.06f, -0.3f), r = AT(0.5f, 0.06f, -0.3f), top = AT(0, -0.14f, -0.22f), low = AT(0, 0.07f, -0.28f), fin = AT(0, -0.32f, -0.4f);
    tri3(nose, l, top, 0xF8D8E0F0u), tri3(nose, r, top, 0xF8F4F6FFu), tri3(nose, low, l, 0xF88088A0u), tri3(nose, low, r, 0xF89098B0u);
    tri3(top, l, low, 0xF8707C9Cu), tri3(top, r, low, 0xF87C88A8u), tri3(fin, top, low, 0xF8E05030u);
    const float len = -0.35f - mu.bass * 0.7f - mu.glow * 0.3f;
    tri3(AT(0, 0, len), AT(-0.12f, 0, -0.27f), AT(0.12f, 0, -0.27f), rgba(1, 0.65f, 0.2f, 0.85f));
    tri3(AT(0, 0, len), AT(0, -0.09f, -0.27f), AT(0, 0.07f, -0.27f), rgba(1, 0.85f, 0.4f, 0.85f));
#undef AT
    for (int i = 0; i < BEES; i++) {
        const v3 p = bee[i].p, m = bee[i].m;
        const float q = sqrtf(m.x * m.x + m.y * m.y + m.z * m.z) + 1e-4f, h = 0.034f * (1.0f + mu.glow), k = 1.6f * h / q;
        const v3 tip = {p.x + m.x * k, p.y + m.y * k, p.z + m.z * k};
        const uint32_t c = hsv(0.12f + (float)i * 0.012f, 0.85f, 1, 0.95f);
        tri3(tip, (v3){p.x - h, p.y + h * 0.5f, p.z}, (v3){p.x + h, p.y + h * 0.5f, p.z}, c);
        tri3(tip, (v3){p.x, p.y - h * 0.7f, p.z}, (v3){p.x + h, p.y + h * 0.5f, p.z}, dimmed(c, 0.7f));
        tri3(tip, (v3){p.x, p.y - h * 0.7f, p.z}, (v3){p.x - h, p.y + h * 0.5f, p.z}, dimmed(c, 0.5f));
    }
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
    {"Tunnel", 8, tunnel_step, d_tunnel},     {"City", 16, city_step, d_city},        {"Halo", 24, halo_step, d_halo},
    {"Pulse", 16, pulse_step, d_pulse},       {"Ridges", 16, ridges_step, d_ridges},
    {"Helix", 20, helix_step, d_helix},       {"Landscape", LA_W, land_step, d_land}, {"Pipe", 100, pipe_step, d_pipe},
    {"Objects", 16, objects_step, d_objects}, {"Flight", 16, flight_step, d_flight},  {"Classic bars", 24, NULL, d_classic},
    {"Mirror bars", 28, NULL, d_mirror},      {"Oscilloscope", 8, NULL, d_scope},     {"Spectrum line", 24, NULL, d_line},
    {"Beat rings", 12, ring_step, d_beat_rings}, {"Top and bottom", 32, NULL, d_edges}, {"Bars", 24, NULL, d_bars},
    {"Hi-fi lights", 16, NULL, d_leds},       {"From the middle", 20, NULL, d_middle}, {"Wave", 8, NULL, d_wave},
    {"Meters", 16, meters_step, d_meters},    {"Orbit", 24, NULL, d_orbit},           {"Rings", 7, NULL, d_frames},
    {"Skyline", 16, skyline_step, d_skyline}, {"Stars", 8, stars_step, d_stars},      {"Tiles", 12, NULL, d_tiles},
    {"Dots", 24, NULL, d_dots},               {"Blocks", 12, NULL, d_blocks},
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
    hist_clock = phase = pace = spin = 0;
    ring_n = 0;
    flow_m = flow_clock = 0;
    flow_to = 0;
    flow_over = flow_deep = blob_m = blob_clock = 0;
    blob_form[0] = blob_form[1] = blob_form[2] = 0;
    blob_shape = 0, blob_turn = 1;
    flow_blob = 1; /* the tunnel is first */
}

void
rv_over_water(rv_water* w) {
    if (all[running].draw != d_flow && all[running].draw != d_flow_blue) {
        *w = (rv_water){0, 0, 0, 0};
        return;
    }
    w->over = flow_over;
    w->sky = 1.0f - ease(flow_over * 1.7f);
    w->gather = ease(blob_m);
    w->sea = (1.0f - ease(flow_deep * 1.8f)) * (1.0f - 0.35f * w->gather);
}

void
rv_step(const int16_t pcm[RV_SAMPLES], int hz, float dt) {
    dt = clampf(dt, 0.001f, 0.05f); /* after a pause, no jump */
    listen(pcm, hz, dt);
    if (all[running].step) {
        all[running].step();
    }
}

void
rv_draw(const bscene_sink* sink, float depth, float alpha) {
    out = sink;
    out_depth = depth;
    out_alpha = (int)(alpha * 256.0f);
    flat_z = 0.003f;
    boxes = 0;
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
