/*
 * ui_shot: draws the Web radio screen (ui_radio.c) on a PC as the console would: the real gfx.c, its commands to the PVR drawn into pictures
 * by a small software renderer here (textures, per pixel sorting). Radio, network and sound are stand-ins.
 *
 *   cd openMenu/src
 *   gcc -O2 -w -DBIOS_FONT_ROM=host_font -DGFX_REGION_BYTE=host_region -include openmenu/test/gfx_host/host_font.h -o ui_shot \
 *       openmenu/test/gfx_host/ui_shot.c openmenu/src/gfx.c openmenu/src/bg_palette.c openmenu/src/ui_radio.c openmenu/src/ui_buttons.c openmenu/src/ui_popup.c openmenu/src/radio_vis.c openmenu/src/visuals.c openmenu/src/netprefs.c openmenu/src/backend/radio_list.c \
 *       bios_engine/src/[a-z]*.c bios_rom/src/[a-z]*.c -Iopenmenu/test/gfx_host/kos -I../external/uthash/include \
 *       -Ibios_engine/include -Ibios_rom/include -Iopenmenu_shared/include -Iopenmenu/src -Iopenmenu/src/backend -lm
 *   ./ui_shot dc_boot.bin <folder>       writes <folder>/radio_*.ppm
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arch/timer.h>
#include <dc/biosfont.h>
#include <dc/pvr.h>
#include <kos/fs.h>
#include <kos/sem.h>
#include <kos/thread.h>

#include <backend/dat_format.h>
#include <bios_case.h>
#include <bios_list.h>
#include <bios_menu.h>
#include <bios_rom.h>

#include "backend/dcnow_net.h"
#include "backend/radio.h"
#include "bg_palette.h"
#include "gfx.h"
#include "radio_vis.h"
#include "visuals.h"
#include "ui_radio.h"

unsigned char host_font[0x100000], host_region = 1;

/* ---- KOS ---- */
static uint64_t clock_us;
uint64_t timer_us_gettime64(void) { return clock_us += 7; }
uint8_t* syscall_font_address(void) { return host_font; }
/* MUSIC=1: a menu disc with a MUSIC folder */
static const char songs_lst[] = "#MUSIC 1\n00000001.MP3\t245\t\tThe Testers\tSong of the Blue Harbor\n00000002.MP3\t187\t\tThe Testers\tNight Ferry\n00000003.MP3\t0\t\t\tRecording 12\n"
                                "00000004.MP3\t312\tDriving\tKite Fighters\tAlpine Circuit (Extended Mix)\n00000005.MP3\t201\tDriving\tMetro Drift\tCity Runner\n";
static int songs_at = -1;
file_t fs_open(const char* p, int m) { return getenv("MUSIC") && strstr(p, "MUSIC.LST") ? (songs_at = 0, 1) : FILEHND_INVALID; }
int fs_close(file_t f) { return 0; }
ssize_t fs_read(file_t f, void* b, size_t n) { memcpy(b, songs_lst, n); return (ssize_t)n; }
size_t fs_total(file_t f) { return sizeof(songs_lst) - 1; }
int sem_init(semaphore_t* s, int v) { return 0; }
int sem_wait(semaphore_t* s) { return 0; }
int sem_signal(semaphore_t* s) { return 0; }
kthread_t* thd_create(int d, void* (*f)(void*), void* a) { return NULL; }
int thd_set_prio(kthread_t* t, int p) { return 0; }
int DAT_init(dat_file* b) { memset(b, 0, sizeof(*b)); return 0; }
int DAT_load_parse(dat_file* b, const char* p) { return 0; }
uint32_t DAT_get_offset_by_ID(const dat_file* b, const char* i) { return 0; }
int DAT_read_file_by_ID(const dat_file* b, const char* i, void* p) { return 0; }
const char* serial_santize_art(const char* i) { return i; }

/* ---- the PVR ---- */
static uint8_t vram[8 << 20], *vbuf;
static size_t vram_n = 32;
static pvr_poly_cxt_t cxts[4096];
static int cxt_n;
#define DEPTH 48
typedef struct { float z; float c[4]; float key; } frag;
static int by_triangle; /* sorted a triangle at a time by its farthest corner, with a depth test, as Flycast's default renderer does; else each pixel, as the console */
static frag (*frags)[DEPTH];
static uint8_t* frag_n;
static float back[640 * 480][3];
static int list_now, skip; /* skip: nothing is painted (frames nobody looks at) */

int pvr_init(pvr_init_params_t* p) { return 0; }
int pvr_shutdown(void) { return 0; }
void* pvr_set_vertbuf(pvr_list_t l, void* b, size_t n) { return NULL; }
void* pvr_vertbuf_tail(pvr_list_t l) { return vbuf; }
pvr_ptr_t pvr_mem_malloc(size_t n) { size_t p = vram_n; vram_n += (n + 31) & ~31u; assert(vram_n < sizeof(vram)); return (pvr_ptr_t)(uintptr_t)p; }
void pvr_mem_free(pvr_ptr_t p) {}
void pvr_txr_load(const void* s, pvr_ptr_t d, size_t n) { memcpy(vram + (uintptr_t)d, s, n); }
void pvr_poly_cxt_col(pvr_poly_cxt_t* d, pvr_list_t l) { memset(d, 0, sizeof(*d)); d->list_type = (int)l; }
void pvr_poly_cxt_txr(pvr_poly_cxt_t* d, pvr_list_t l, int f, int w, int h, pvr_ptr_t a, int fi) { pvr_poly_cxt_col(d, l); d->txr.enable = 1; d->txr.filter = fi; d->txr.width = w; d->txr.height = h; d->txr.format = f; d->txr.base = a; }
void pvr_poly_compile(pvr_poly_hdr_t* d, const pvr_poly_cxt_t* c) { memset(d, 0, sizeof(*d)); cxts[cxt_n] = *c; d->w[0] = 0x80000000u; d->w[1] = (uint32_t)cxt_n++; assert(cxt_n < 4096); }

static uint32_t twiddle(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t m = w < h ? w : h, r = 0, b = 0;
    for (uint32_t i = 1; i < m; i <<= 1) { r |= (y & i ? 1u : 0u) << b++; r |= (x & i ? 1u : 0u) << b++; }
    return r | ((w < h ? y : x) / m) * m * m;
}
static void texel(const pvr_poly_cxt_t* c, int x, int y, float o[4]) {
    const uint8_t* t = vram + (uintptr_t)c->txr.base;
    const int w = c->txr.width, h = c->txr.height, f = c->txr.format;
    uint16_t v;
    const int raw = (f & PVR_TXRFMT_NONTWIDDLED) != 0;
    if (f & PVR_TXRFMT_VQ_ENABLE) { int i = t[2048 + (raw ? (y / 2) * (w / 2) + x / 2 : twiddle(x / 2, y / 2, w / 2, h / 2))]; memcpy(&v, t + i * 8 + ((x & 1) * 2 + (y & 1)) * 2, 2); }
    else { memcpy(&v, t + (raw ? (uint32_t)(y * w + x) : twiddle(x, y, w, h)) * 2, 2); }
    const int col = f & (7 << 27);
    if (col == PVR_TXRFMT_RGB565) { o[0] = 1; o[1] = (v >> 11) / 31.f; o[2] = ((v >> 5) & 63) / 63.f; o[3] = (v & 31) / 31.f; }
    else if (col == PVR_TXRFMT_ARGB4444) { o[0] = (v >> 12) / 15.f; o[1] = ((v >> 8) & 15) / 15.f; o[2] = ((v >> 4) & 15) / 15.f; o[3] = (v & 15) / 15.f; }
    else { o[0] = v >> 15; o[1] = ((v >> 10) & 31) / 31.f; o[2] = ((v >> 5) & 31) / 31.f; o[3] = (v & 31) / 31.f; }
}
static int wrap(int v, int n, int flip, int clamp) {
    if (clamp) return v < 0 ? 0 : v >= n ? n - 1 : v;
    int k = v >= 0 ? v / n : -((n - 1 - v) / n); v -= k * n;
    return flip && (k & 1) ? n - 1 - v : v;
}
static void sample(const pvr_poly_cxt_t* c, float u, float v, float o[4]) {
    const int fu = c->txr.uv_flip & PVR_UVFLIP_U, fv = c->txr.uv_flip & PVR_UVFLIP_V, cu = c->txr.uv_clamp & PVR_UVCLAMP_U, cv = c->txr.uv_clamp & PVR_UVCLAMP_V;
    const int w = c->txr.width, h = c->txr.height;
    if (c->txr.filter == PVR_FILTER_NONE) { texel(c, wrap((int)floorf(u * w), w, fu, cu), wrap((int)floorf(v * h), h, fv, cv), o); return; }
    float x = u * w - .5f, y = v * h - .5f; int x0 = (int)floorf(x), y0 = (int)floorf(y);
    memset(o, 0, 16);
    for (int k = 0; k < 4; k++) { float t[4], a = (k & 1 ? x - x0 : 1 - (x - x0)) * (k & 2 ? y - y0 : 1 - (y - y0)); texel(c, wrap(x0 + (k & 1), w, fu, cu), wrap(y0 + (k >> 1), h, fv, cv), t); for (int i = 0; i < 4; i++) o[i] += a * t[i]; }
}
static void tri(const pvr_poly_cxt_t* c, const pvr_vertex_t* v) {
    const pvr_vertex_t *a = v, *b = v + 1, *d = v + 2;
    float area = (b->x - a->x) * (d->y - a->y) - (d->x - a->x) * (b->y - a->y);
    if (fabsf(area) < 1e-6f) return;
    int x0 = (int)fmaxf(0, floorf(fminf(a->x, fminf(b->x, d->x)))), x1 = (int)fminf(639, ceilf(fmaxf(a->x, fmaxf(b->x, d->x))));
    int y0 = (int)fmaxf(0, floorf(fminf(a->y, fminf(b->y, d->y)))), y1 = (int)fminf(479, ceilf(fmaxf(a->y, fmaxf(b->y, d->y))));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float px = x + .5f, py = y + .5f;
        float w1 = ((px - a->x) * (d->y - a->y) - (d->x - a->x) * (py - a->y)) / area, w2 = ((b->x - a->x) * (py - a->y) - (px - a->x) * (b->y - a->y)) / area, w0 = 1 - w1 - w2;
        const float e = 1e-6f; /* edges: the top left rule is close enough */
        if (w0 < -e || w1 < -e || w2 <= -e || (w0 <= 0 && area < 0) || (w1 <= 0 && area < 0)) continue;
        const float z = w0 * a->z + w1 * b->z + w2 * d->z, *unused = NULL; (void)unused;
        float k[4], s[4];
        for (int i = 0; i < 4; i++) { int sh = 24 - 8 * i; k[i] = (w0 * a->z * ((a->argb >> sh) & 255) + w1 * b->z * ((b->argb >> sh) & 255) + w2 * d->z * ((d->argb >> sh) & 255)) / z / 255.f; s[i] = c->gen.specular ? (w0 * ((a->oargb >> sh) & 255) + w1 * ((b->oargb >> sh) & 255) + w2 * ((d->oargb >> sh) & 255)) / 255.f : 0; }
        if (c->txr.enable) { float t[4]; sample(c, (w0 * a->z * a->u + w1 * b->z * b->u + w2 * d->z * d->u) / z, (w0 * a->z * a->v + w1 * b->z * b->v + w2 * d->z * d->v) / z, t); for (int i = 0; i < 4; i++) k[i] *= t[i]; for (int i = 1; i < 4; i++) k[i] = fminf(1, k[i] + s[i]); }
        const int at = y * 640 + x;
        if (list_now == PVR_LIST_OP_POLY) { memcpy(back[at], k + 1, 12); continue; }
        if (k[0] <= 0 || frag_n[at] >= DEPTH) continue;
        frag* f = &frags[at][frag_n[at]++]; f->z = z; memcpy(f->c, k, 16); f->key = by_triangle ? fminf(a->z, fminf(b->z, d->z)) : z;
    }
}
int pvr_prim(const void* data, size_t size) {
    const pvr_vertex_t* v = data; static const pvr_poly_cxt_t* c; int run = 0;
    for (size_t i = 0; i < size / 32; i++) {
        if ((v[i].flags >> 28) < 0xE) { c = &cxts[((const uint32_t*)&v[i])[1]]; run = 0; continue; }
        if (++run >= 3 && !skip) tri(c, &v[i - 2]);
        if (v[i].flags == PVR_CMD_VERTEX_EOL) run = 0;
    }
    return 0;
}
void pvr_vertbuf_written(pvr_list_t l, size_t n) { list_now = l; pvr_prim(vbuf, n); }
int pvr_wait_ready(void) { return 0; }
int pvr_get_stats(pvr_stats_t* s) { memset(s, 0, sizeof(*s)); return 0; }
void pvr_set_bg_color(float r, float g, float b) {}
void pvr_scene_begin(void) { cxt_n = 0; memset(frag_n, 0, 640 * 480); }
int pvr_list_begin(pvr_list_t l) { list_now = l; return 0; }
int pvr_list_finish(void) { return 0; }
int pvr_scene_finish(void) { return 0; }
int pvr_set_presort_mode(int p) { return 0; }

static void shot(const char* dir, const char* name) {
    char path[300];
    snprintf(path, sizeof(path), "%s/radio_%s.ppm", dir, name);
    FILE* o = fopen(path, "wb");
    fprintf(o, "P6 640 480 255\n");
    for (int i = 0; i < 640 * 480; i++) {
        for (int a = 1; a < frag_n[i]; a++) { frag t = frags[i][a]; int b = a; for (; b > 0 && frags[i][b - 1].key > t.key; b--) frags[i][b] = frags[i][b - 1]; frags[i][b] = t; }
        float* c = back[i], z = 0;
        for (int a = 0; a < frag_n[i]; a++) if (!by_triangle || (frags[i][a].z >= z && ((z = frags[i][a].z), 1))) for (int k = 0; k < 3; k++) c[k] = c[k] * (1 - frags[i][a].c[0]) + frags[i][a].c[k + 1] * frags[i][a].c[0];
        for (int k = 0; k < 3; k++) fputc((int)(fminf(1, fmaxf(0, c[k])) * 255 + .5f), o);
    }
    fclose(o);
}

/* ---- what the screen talks to ---- */
static radio_status_t rs;
static int is_song;
static dcnow_status_t cs;
static int vol = 80;
void sound_sfx(int s) {}
void dcnow_conn_poll(dcnow_status_t* o) { *o = cs; }
void dcnow_conn_autostart(void) { cs.state = DCNOW_CONN_CONNECTING; }
void radio_play(const rl_station* s) { memset(&rs, 0, sizeof(rs)); strcpy(rs.station, s->name); strcpy(rs.title, s->by); is_song = rl_is_song(s); rs.state = is_song ? RADIO_PLAYING : RADIO_WAITING; rs.kbps = 192; rs.seconds = 73; }
void radio_stop(void) { rs.state = RADIO_OFF; }
void radio_status(radio_status_t* o) { *o = rs; }
void radio_set_volume(int v) { vol = v < 0 ? 0 : v > 100 ? 100 : v; }
int radio_volume(void) { return vol; }
int radio_is_song(void) { return is_song; }
void radio_tick(int online) {}
/* Something like music: 120 beats a minute with a kick, a bass line, chords, a melody and hats. */
int heard_now(int16_t* out, int n) {
    if (rs.state != RADIO_PLAYING) { memset(out, 0, n * 2); return 0; }
    static const float bass[4] = {55, 65.4f, 49, 73.4f}, tune[8] = {440, 523, 659, 587, 523, 784, 659, 494};
    for (int i = 0; i < n; i++) {
        const double t = clock_us * 1e-6 + i / 44100.0, b = fmod(t, 0.5), e = fmod(t, 0.25);
        const int bar = (int)(t / 2) & 3, note = (int)(t * 4) & 7;
        double v = 0.5 * exp(-b * 14) * sin(2 * M_PI * (50 * b + 6 * (1 - exp(-b * 30))));
        v += 0.22 * sin(2 * M_PI * bass[bar] * t) + 0.1 * sin(4 * M_PI * bass[bar] * t);
        for (int k = 0; k < 3; k++) v += 0.05 * sin(2 * M_PI * bass[bar] * (double[]){4, 5.04, 5.99}[k] * t);
        for (int h = 1; h < 6; h++) v += 0.14 / h * exp(-e * 6) * sin(2 * M_PI * h * tune[note] * t);
        v += 0.1 * exp(-e * 40) * ((rand() & 0xFFFF) / 32768.0 - 1);
        out[i] = (int16_t)(fmax(-1, fmin(1, v)) * 30000);
    }
    return 44100;
}

static bmenu menu;
static unsigned most;
static enum { RADIO, MAIN, LIST } where;
static blist list;
/* The CD case beside the list, as ui_bios.c draws it (draw_side_card, near_sink), and how far back it reaches against the visualizer. */
static bcase cd_case;
static int viewer;
static float case_back = 9, vis_front;
static void near_tri(void* user, const bscene_vtx v[3], bscene_texref t) {
    bscene_vtx n[3];
    for (int i = 0; i < 3; i++) { n[i] = v[i]; n[i].invw *= 4.0f; case_back = fminf(case_back, n[i].invw); }
    gfx_sink()->triangle(NULL, n, t);
}
static const bscene_sink near_case = {NULL, near_tri, NULL, NULL, NULL};
static void vis_strip(void* user, const bscene_vtx* v, int n, bscene_texref t) {
    for (int i = 0; i < n; i++) vis_front = fmaxf(vis_front, v[i].invw);
    gfx_sink()->strip(NULL, v, n, t);
}
static const bscene_sink vis_sink = {NULL, NULL, NULL, vis_strip, NULL};
static int back_colour, dark, saver;
static void frames(int n) {
    while (n--) {
        skip = n > 0; clock_us += 16683;
        const int full = where == RADIO && urd_full_screen();
        bmenu_update(&menu);
        if (where == RADIO) urd_sync();
        uint32_t t, b; dcbg_gradient(&menu.bg, &t, &b); bg_palette_apply(back_colour, dark, &t, &b); vs_ground(full, &t, &b);
        gfx_set_autosort(1); menu.hw_autosort = 1;
        vs_tick(full); gfx_set_ground_far(!full && vs_background()); gfx_begin_frame(t, b);
        vs_draw_waves(&menu.bg, full, gfx_sink());
        if (!full && vs_background()) vs_draw(0, &vis_sink);
        if (where == RADIO) urd_draw();
        if (where == MAIN) bmenu_draw_objects(&menu, gfx_sink());
        if (where == LIST) {
            bcase_step(&cd_case);
            if (viewer) { /* Y: turned all the way round, zoomed in and out */
                const float rot[3] = {20.0f * sinf(clock_us * 1e-6f), clock_us * 60e-6f, 0};
                bcase_draw_posed(&cd_case, &menu.scene, 440, 210, 300 * (1.35f + 0.85f * sinf(clock_us * 0.4e-6f)), rot, NULL, NULL, &near_case);
            } else {
                float top, h;
                blist_selected_row_px(&list, &top, &h);
                bscene_draw_frame(&menu.scene, 236.5f, 24, blist_row_right_px() - 40, 420, top, h, -355.5f, gfx_sink());
                list.disc_number = 0; blist_sync(&list); blist_draw(&list, gfx_sink());
                bscene_draw_plate(&menu.scene, 40, 70, 186, 192 + BLIST_SIDE_DY, -357, gfx_sink());
                bcase_draw(&cd_case, &menu.scene, 133, 136 + BLIST_SIDE_DY / 2.0f, 118 * (1 + BLIST_SIDE_CASE_PCT / 100.0f), NULL, NULL, &near_case);
            }
        }
        if (saver) {
            float at[6][3];
            for (int b = 0; b < 6; b++) { const float a = clock_us * 0.35e-6f + b * 1.9f; at[b][0] = 320 + 270 * sinf(a * (1 + b * 0.13f)), at[b][1] = 240 + 180 * cosf(a * (1.3f - b * 0.09f)), at[b][2] = 40 + 30 * sinf(a * 0.7f + b); }
            assert(vs_lights(at, gfx_sink()));
        }
        gfx_end_frame();
        gfx_stats gs; gfx_stats_take(&gs); most = gs.vertices > most ? gs.vertices : most;
    }
}
static void press(const char* keys) {
    for (; *keys; keys++) { urd_handle(*keys == 'U' ? BTN_UP : *keys == 'D' ? BTN_DOWN : *keys == 'L' ? BTN_LEFT : *keys == 'R' ? BTN_RIGHT : *keys == 'A' ? BTN_A : *keys == 'B' ? BTN_B : *keys == 'Y' ? BTN_Y : *keys == 'X' ? BTN_X : *keys == 'S' ? BTN_START : *keys == 'P' ? BTN_PAGE_DOWN : BTN_PAGE_UP); frames(1); }
}

int main(int argc, char** argv) {
    static uint8_t data[BIOS_ROM_SIZE];
    FILE* f = fopen(argv[1], "rb");
    size_t n = fread(data, 1, sizeof(data), f);
    static bios_rom rom;
    assert(argc > 2 && bios_rom_init(&rom, data, n) == 0);
    memcpy(host_font, data + 0x100020, sizeof(host_font) - 0x20);
    vbuf = aligned_alloc(32, 1 << 20);
    frags = calloc(640 * 480, sizeof(*frags));
    frag_n = calloc(640 * 480, 1);
    gfx_init(&rom);
    bmenu_init(&menu, &rom, NULL);
    vs_set_scene(&menu.scene);
    urd_open(&menu, 0, !getenv("OFFLINE"));
    if (getenv("MUSIC")) {
        frames(90); shot(argv[2], "m1_stopped");
        press("A"); frames(60); shot(argv[2], "m2_song");
        press("RRY"); frames(130); shot(argv[2], "m2_options"); press("LL"); press("Y"); frames(130);
        press("X"); frames(3); shot(argv[2], "m3_more"); press("B");
        press("LLA"); frames(3); shot(argv[2], "m4_list"); press("B"); frames(3); shot(argv[2], "m5_folders");
        press("DA"); frames(3); shot(argv[2], "m6_folder"); press("DA"); rs.state = RADIO_ENDED; urd_tick(0, 0); frames(60); shot(argv[2], "m7_next");
        return 0;
    }
    frames(90); shot(argv[2], "1_stopped");
    press("U"); frames(2); shot(argv[2], "1_dial");
    press("RR"); frames(4); shot(argv[2], "1_dial_turning"); frames(60);
    press("LLL"); frames(60); shot(argv[2], "1_dial_cd"); press("R"); press("D");
    press("LLA"); frames(2); shot(argv[2], "2_stations");
    press("DDDDDDDDDDDDDDDDDD"); frames(2); shot(argv[2], "3_scrolled");
    press("YDDY"); press("B"); frames(130); shot(argv[2], "4_genres");
    press("DDDDDDDDDD"); frames(2); shot(argv[2], "5_genres_scrolled");
    press("ADDDRA"); frames(40); shot(argv[2], "6_going_online");
    cs.state = DCNOW_CONN_ONLINE; rs.state = RADIO_BUFFERING; rs.buffered = 40; frames(5); shot(argv[2], "7_loading");
    rs.state = RADIO_PLAYING; rs.kbps = 128; rs.seconds = 754; strcpy(rs.title, "The Long Name of a Band - A Song with a Title That Does Not Fit"); frames(400); shot(argv[2], "8_playing");
    press("X"); frames(3); shot(argv[2], "9_more");
    press("BLLA"); frames(2); shot(argv[2], "a_list_playing");
    press("BUUUUUUUUUUUA"); frames(3); shot(argv[2], "b_favorites");
    press("B"); press("B"); rs.state = RADIO_FAILED; strcpy(rs.note, "Needs HTTPS: not possible here"); frames(130); shot(argv[2], "c_failed");
    if (getenv("PADS")) { np_set_around(1); vs_plugged(atoi(getenv("PADS")), atoi(getenv("CARDS"))); } /* bits, around the blob */
    if (argc > 3) { /* a third argument: from the ripples to the tunnel and back, for a film (number of the visualizer) */
        rs.state = RADIO_PLAYING; strcpy(rs.title, "Night Train - Long Way Home"); vs_choose(atoi(argv[3]) - 1); if (argc > 4) press("XDDDA"); frames(argc > 5 ? atoi(argv[5]) : 1660);
        saver = !strcmp(argc > 4 ? argv[4] : "", "saver");
        for (int i = 0; i < (argc > 6 ? atoi(argv[6]) : 260); i++) { char name[40]; frames(2); snprintf(name, sizeof(name), "flow_%03d", i); shot(argv[2], name); }
        return 0;
    }
    /* the visualizers: each one twice */
    rs.state = RADIO_PLAYING; frames(2); vs_choose(0); press("XDDDA"); frames(40); shot(argv[2], "d_visualizer");
    for (int i = 0; i < rv_count(); i++) {
        char name[40];
        most = 0;
        frames(420); snprintf(name, sizeof(name), "vis_%02d_a", i + 1); shot(argv[2], name);
        frames(131); snprintf(name, sizeof(name), "vis_%02d_b", i + 1); shot(argv[2], name);
        printf("%-16s %5u vertices\n", rv_name(i), most);
        press("R");
    }
    /* behind the menu */
    static const char* const titles[] = {"Shenmue II", "Crazy Taxi 2", "Sonic Adventure 2", "Jet Set Radio", "Skies of Arcadia", "Power Stone 2", "Soul Calibur", "Rez", "Ikaruga"};
    static const char* const icons[] = {"Play", "File", "Music", "Settings"};
    press("B"); frames(60); shot(argv[2], "f_behind_player");
    where = MAIN; bmenu_show_main(&menu, 0);
    for (int i = 0; i < 4; i++) gfx_set_label((uint16_t)BMENU_ID_ICON(i), icons[i]);
    gfx_set_label(BMENU_ID_HEADER, "23/12/2026 18:27");
    for (int i = 0; i < rv_count(); i++) { char name[40]; vs_choose(i); frames(300); snprintf(name, sizeof(name), "main_%02d", i + 1); shot(argv[2], name); }
    where = LIST; blist_open(&list, &menu, 7, 300); blist_goto(&list, 10); list.side = 1; bcase_init(&cd_case); bcase_show(&cd_case, BMODEL_CASE_WHITE, "T-1", 1);
    for (int i = 0; i < 7; i++) gfx_set_label((uint16_t)BLIST_TEXT_ID(i), titles[i]);
    for (int i = 0; i < rv_count(); i++) { char name[40]; vs_choose(i); frames(300); snprintf(name, sizeof(name), "list_%02d", i + 1); shot(argv[2], name); }
    printf("list: the case is at %g and nearer, the visualizers at %g and farther\n", case_back, vis_front);
    viewer = 1; case_back = 9;
    for (int i = 0; i < rv_count(); i++) { vs_choose(i); frames(400); if (i % 6 == 0) { char name[40]; snprintf(name, sizeof(name), "viewer_%02d", i + 1); shot(argv[2], name); } }
    printf("case viewer: the case is at %g and nearer, the visualizers at %g and farther\n", case_back, vis_front);
    viewer = 0; rs.state = RADIO_OFF; frames(260); shot(argv[2], "g_waves_again");
    return 0;
}
