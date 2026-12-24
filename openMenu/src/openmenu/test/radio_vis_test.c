/*
 * radio_vis_test: the web radio's visualizers (radio_vis.c) on a PC: the spectrum, the beats, and that every picture survives any sound and any
 * frame time without a number that is none. In CI.
 *   cd openMenu/src && gcc -O1 -g -fsanitize=address,undefined -Ibios_engine/include -Ibios_rom/include -Iopenmenu/src openmenu/test/radio_vis_test.c -lm -o t && ./t
 */
#include <stdio.h>
#include <stdlib.h>

#include "../src/radio_vis.c"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); bad++; } } while (0)

static int verts, wrong;
static void
strip(void* user, const bscene_vtx* v, int n, bscene_texref t) {
    (void)user, (void)t;
    wrong += n < 3;
    for (int i = 0; i < n; i++) {
        /* in front of the ground (0.001), behind the panes (0.4); not so far out that the TA would mind */
        wrong += !(v[i].invw > 0.001f && v[i].invw < 0.4f) || !(fabsf(v[i].x) < 20000.0f) || !(fabsf(v[i].y) < 20000.0f);
    }
    verts += n;
}

int
main(void) {
    static int16_t pcm[RV_SAMPLES];
    const bscene_sink sink = {.strip = strip};

    /* a tone is loudest in its own band, as loud as it is, whatever the sample rate */
    for (int hz = 22050; hz <= 48000; hz += hz < 40000 ? 22050 : 3900) {
        for (float f = 200; f < 9000; f *= 1.37f) {
            rv_start(11); /* 24 bands */
            for (int i = 0; i < RV_SAMPLES; i++) pcm[i] = (int16_t)(16000 * sinf(2 * PI * f * (float)i / (float)hz));
            for (int k = 0; k < 30; k++) rv_step(pcm, hz, 1.0f / 60);
            int best = 0;
            float peak = 0;
            for (int i = 1; i < mu.n; i++) best = mu.soft[i] > mu.soft[best] ? i : best;
            for (int k = 1; k < FFT_N; k++) peak = mag[k] > peak ? mag[k] : peak;
            const float want = logf(f / 50) / logf(14000.0f / 50) * (float)mu.n;
            CHECK(fabsf((float)best + 0.5f - want) < 1.3f);
            CHECK(peak > 0.40f && peak < 0.50f); /* half of full scale; the window rounds it off a little */
        }
    }

    /* four beats in two seconds at 120 a minute, over a bass that goes on */
    rv_start(0);
    for (int fr = 0, was = 0; fr < 600; fr++) {
        for (int i = 0; i < RV_SAMPLES; i++) {
            const float t = (float)fr / 60 + (float)i / 44100, b = fmodf(t, 0.5f);
            pcm[i] = (int16_t)(5000 * sinf(2 * PI * 70 * t) + 18000 * expf(-b * 14) * sinf(2 * PI * 55 * b));
        }
        rv_step(pcm, 44100, 1.0f / 60);
        if (fr == 240) was = mu.beats;
        if (fr == 599) CHECK(mu.beats - was >= 11 && mu.beats - was <= 13);
    }

    /* anything else */
    srand(1);
    for (int w = 0; w < rv_count(); w++) {
        CHECK(rv_name(w)[0]);
        rv_start(w);
        int most = 0;
        for (int fr = 0; fr < 4000; fr++) {
            const int kind = fr / 200 % 5;
            for (int i = 0; i < RV_SAMPLES; i++) {
                pcm[i] = kind == 0 ? 0 : kind == 1 ? (int16_t)((unsigned)rand() * 7u) : kind == 2 ? ((i / 40) & 1 ? 32767 : -32768) : kind == 3 ? (int16_t)(rand() % 3 - 1) : (int16_t)((i + fr * 99) * 300);
            }
            rv_step(pcm, kind == 0 && fr & 1 ? 0 : kind == 1 ? 8000 : 44100, fr % 97 == 0 ? 0 : fr % 89 == 0 ? 9 : 1.0f / 60);
            verts = 0;
            rv_draw(&sink, 1, 1);
            most = verts > most ? verts : most;
        }
        CHECK(most > 10 && most < 8000); /* the PVR's buffer takes 16000 */
        if (wrong) printf("%s: %d bad corners\n", rv_name(w), wrong);
        bad += wrong != 0;
        wrong = 0;
    }
    /* the screensaver's lights */
    rv_start(1);
    for (int fr = 0; fr < 20000; fr++) {
        const float balls[6][3] = {{0, 0, 20}, {640, 480, 14}, {320, 240, 90}, {-300, 200, 30}, {900, 100, 30}, {100, 400, 60}};
        for (int i = 0; i < RV_SAMPLES; i++) pcm[i] = (int16_t)(fr / 900 % 3 ? rand() % 30000 - 15000 : 0);
        rv_step(pcm, fr / 900 % 5 ? 44100 : 0, 1.0f / 60);
        rv_lights(&sink, balls, fr % 700 < 100 ? (float)(fr % 700) * 0.01f : 1, 0.3f);
    }
    CHECK(!wrong);
    wrong = 0;
    CHECK(rv_name(-1)[0] == 0 && rv_name(rv_count())[0] == 0);
    printf(bad ? "%d failed\n" : "radio_vis ok\n", bad);
    return bad != 0;
}
