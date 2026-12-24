#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "gfx.h"
#include <bios_cdplayer.h>
#include <bios_files.h>
#include <bios_list.h>
#include <bios_menu.h>
#include <bios_page.h>
#include <bios_rom.h>
#include <bios_models.h>
#include <radio_vis.h>
#include "globe.h"
#include "visuals.h"
void say(const char*, ...); void cost_mark(void); int hx_open(const char*, int); int hx_read(int, void*, int);
extern unsigned char host_font[0x100000]; extern unsigned long prim_calls, prim_bytes;
static void
page_row(void* user, int index, bpage_row* out) {
    (void)user;
    out->icon = index < 4 ? BPAGE_ICON_BIOS(index) : BPAGE_ICON_DIGIT(index - 4);
}

static const char* const titles[] = {"Shenmue II", "Crazy Taxi 2 (Disc 1)", "Sonic Adventure 2: The Trial", "Jet Set Radio",
                                     "Skies of Arcadia (Disc 2)", "Power Stone 2", "Soul Calibur", "Rez", "Ikaruga",
                                     "Marvel vs. Capcom 2", "Grandia II", "Space Channel 5: Part 2"};
enum { SC_MAIN, SC_MAIN_MOVE, SC_LIST, SC_LIST_SCROLL, SC_SETTINGS, SC_FILES, SC_CD, SC_CASE, SC_PAGE, SC_N };
static const char* const sc_name[SC_N] = {"main menu, at rest", "main menu, changing icon", "game list, at rest",
                                          "game list, scrolling", "settings page", "memory card grid", "CD player", "case, new title every 20 frames", "list, new page every 20 frames"};

static void
survey_one(const bios_rom* rom, int sc, int frames) {
    static bmenu menu;
    static blist list;
    static bpage page;
    static bfiles files;
    static bcdplayer cd;
    bmenu_init(&menu, rom, NULL);
    bmenu_show_main(&menu, 0);
    if (getenv("SURVEY_WARM")) { /* as ui_bios.c at start-up: the main menu, then the other screens */
        bmenu_prewarm(&menu, gfx_warm_sink(), 60);
        static bvm before;
        memcpy(&before, &menu.vm, sizeof(bvm));
#ifndef OLD_TREE /* the code before bmenu_prewarm_screens existed (for before/after comparisons) */
        bmenu_prewarm_screens(&menu, gfx_warm_sink(), page_row, NULL, 10);
#endif
        if (memcmp(&before, &menu.vm, sizeof(bvm)) != 0) {
            printf("PREWARM CHANGED THE MENU\n");
        }
    }
    menu.hw_autosort = gfx_set_autosort(1); /* every screen of ui_bios.c: the PVR sorts, not the CPU */
    switch (sc) {
        case SC_MAIN:
        case SC_MAIN_MOVE:
            bmenu_show_main(&menu, 0);
            break;
        case SC_LIST:
        case SC_LIST_SCROLL:
        case SC_PAGE:
            blist_open(&list, &menu, 7, 300);
            blist_goto(&list, 10);
            break;
        case SC_SETTINGS:
            bpage_open(&page, &menu, 10);
            break;
        case SC_FILES:
            bfiles_open(&files, &menu, 0);
            files.present[0] = files.present[2] = files.present[3] = 1;
            break;
        case SC_CD:
            bcd_open(&cd, &menu, 1, 12, 3725);
            break;
    }
    gfx_stats st;
    unsigned long tris = 0, calls_before = prim_calls, bytes_before = prim_bytes;
    unsigned text_uploads = 0, headers = 0, vertices = 0;
    double total = 0, worst = 0, setup_frames = 90, first_worst = 0;
    int measured = 0;
    gfx_stats_take(&st);
    for (int f = 0; f < frames + (int)setup_frames; f++) {
        if (f >= (int)setup_frames) cost_mark();
        double t0 = 0;
        if (sc == SC_MAIN_MOVE && f % 45 == 0) {
            bmenu_select(&menu, (f / 45) % 4);
        }
        if (sc == SC_LIST_SCROLL && f % 5 == 0) {
            blist_move(&list, 1);
        }
        bmenu_update(&menu);
        for (int s = 0; s < 7; s++) {
            gfx_set_label((uint16_t)BLIST_TEXT_ID(s), titles[(s + (sc == SC_LIST_SCROLL ? f / 5 : 0)) % 12]);
            if (sc == SC_PAGE) { static char pg[7][40]; snprintf(pg[s], 40, "A game of page %d, row %d", f / 20, s); gfx_set_label((uint16_t)BLIST_TEXT_ID(s), pg[s]); }
            gfx_set_label((uint16_t)BPAGE_TEXT_ID(s), titles[s % 12]);
        }
        if (sc <= SC_MAIN_MOVE) {
            static const char* const icons[] = {"Play", "File", "Music", "Settings"};
            for (int i = 0; i < 4; i++) {
                gfx_set_label((uint16_t)BMENU_ID_ICON(i), icons[i]);
            }
            gfx_set_label(BMENU_ID_HEADER, "10/10/2026 10:27");
        }
        gfx_begin_frame(0xFF204080u, 0xFF80C0FFu);
        bscene_draw_background(&menu.bg, gfx_sink());
        switch (sc) {
            case SC_MAIN:
            case SC_MAIN_MOVE:
                menu.hw_autosort = 1; bmenu_draw_objects(&menu, gfx_sink());
                break;
            case SC_LIST:
            case SC_LIST_SCROLL:
            case SC_PAGE:
                list.disc_number = 2;
                blist_sync(&list);
                blist_draw(&list, gfx_sink());
                break;
            case SC_CASE: {
                float rot[3] = {0.0f, (float)(f % 360), 0.0f};
                gfx_model_bind_front("T1234N"); gfx_model_bind_title(titles[(f / 20) % 12], "T-1234N");
                bscene_draw_model(&menu.scene, BMODEL_CASE_PAL, 480.0f, 240.0f, 1.0f, rot, gfx_sink());
                break; }
            case SC_SETTINGS:
                bpage_sync(&page, page_row, NULL);
                bpage_draw(&page, gfx_sink());
                break;
            case SC_FILES:
                bfiles_sync(&files);
                bfiles_draw(&files, gfx_sink());
                break;
            case SC_CD:
                bcd_sync(&cd);
                bcd_draw(&cd, gfx_sink());
                break;
        }
        gfx_end_frame();
        double dt = 0;
        if (f >= (int)setup_frames) cost_mark();
        if (f < 12 && dt > first_worst) {
            first_worst = dt;
        }
        gfx_stats_take(&st);
        if (f >= (int)setup_frames) { /* the first frames fill the caches: not counted */
            total += dt;
            if (dt > worst) {
                worst = dt;
            }
            tris += gfx_triangles();
            text_uploads += st.text_uploads;
            headers += st.headers;
            vertices += st.vertices;
            measured++;
        }
    }
    (void)calls_before;
    (void)bytes_before;
    bmenu_free(&menu);
    if (getenv("SURVEY_FIRST")) {
        if (0) say("%-26s slowest of the first 12 frames: %6.0f us (a frame at rest: %4.0f)\n", sc_name[sc], first_worst, total / measured);
        bmenu_free(&menu);
        return;
    }
    say("%s: %u tris %u vtx %u hdr\n", sc_name[sc], (unsigned)(tris / measured), vertices / measured, headers / measured);
}

/* what visuals.c wants besides the falling things' drawer */
int heard_now(int16_t* o, int n) { return 0; }
int np_visualizer(void) { return 0; }
int np_around(void) { return 1; }
void np_set_visualizer(int v) {}

/* the Internet screen's globe with 60 players on it */
static void
survey_globe(void) {
    for (int f = 0; f < 210; f++) {
        if (f >= 90) cost_mark();
        gfx_begin_frame(0xFFB4B1B4u, 0xFFB4B1B4u);
        globe_draw(gfx_sink(), 160, 180, 106, 24, (float)f * 0.3f, 0.42f, 1);
        for (int i = 0; i < 60; i++) {
            float x, y;
            if (globe_point(160, 180, 106, 24, (float)f * 0.3f, (float)(i * 37 % 120 - 60), (float)(i * 71 % 360 - 180), &x, &y) > 0.06f) globe_light(gfx_sink(), x, y, 10, 0.43f, 0xFFFF9E10u, 0xFFFFFFC0u);
        }
        gfx_end_frame();
        if (f >= 90) cost_mark();
    }
    say("globe, 60 players: %u tris\n", gfx_triangles());
}

/* the screensaver with music */
static void
survey_lights(void) {
    static int16_t song[8192] __attribute__((aligned(32)));
    static const float balls[6][3] = {{100, 100, 30}, {200, 300, 40}, {300, 200, 60}, {400, 100, 30}, {500, 400, 50}, {600, 200, 80}};
    for (int i = 0; i < 8192; i++) song[i] = (int16_t)(((i * 167) & 16383) - 8192 + (i % 4096 < 1024 ? ((i / 200) & 1 ? 9000 : -9000) : 0));
    rv_start(1);
    for (int f = 0; f < 1800; f++) { /* 30 s: the last ones are two at once */
        rv_step(song + (f * 736) % (8192 - RV_SAMPLES), 44100, 1.0f / 60.0f);
        gfx_begin_frame(0, 0);
        if (f >= 1500) cost_mark();
        rv_lights(gfx_sink(), balls, 1, 1);
        if (f >= 1500) cost_mark();
        gfx_end_frame();
    }
}

/* a visualizer of the web radio: only its own work, the menu is not drawn */
static void
survey_vis(const bios_rom* rom, int which, int pads, int cards) {
    static bmenu menu;
    bmenu_init(&menu, rom, NULL);
    vs_set_scene(&menu.scene);
    vs_plugged(pads, cards); /* around the blob */
    static int16_t song[8192] __attribute__((aligned(32)));
    unsigned s = 1, tris = 0;
    int low = 0;
    for (int i = 0; i < 8192; i++) { /* a saw, noise, and a thump twice a round */
        s = s * 1103515245u + 12345u;
        low = i % 4096 < 1024 ? ((i / 200) & 1 ? 9000 : -9000) : 0;
        song[i] = (int16_t)(((i * 167) & 16383) - 8192 + (int)((s >> 18) & 4095) - 2048 + low);
    }
    gfx_decal_override(RV_TEXLIST, gfx_wave_picture());
    gfx_set_autosort(1);
    rv_start(which);
    for (int f = 0; f < 2400 && which >= 30; f++) rv_step(song + (f * 736) % (8192 - RV_SAMPLES), 44100, 1.0f / 60.0f); /* what the water turns into */
    for (int f = 0; f < 210; f++) {
        if (f >= 90) cost_mark();
        rv_step(song + (f * 736) % (8192 - RV_SAMPLES), 44100, 1.0f / 60.0f);
        gfx_begin_frame(0xFF000000u, 0xFF000000u);
        rv_draw(gfx_sink(), 1, 1);
        gfx_end_frame();
        if (f >= 90) cost_mark();
        tris = gfx_triangles() > tris ? gfx_triangles() : tris;
    }
    say("%s: %u tris at most\n", rv_name(which), tris);
}

int main(int argc, char** argv) {
    static uint8_t data[BIOS_ROM_SIZE] __attribute__((aligned(32)));
    int f = hx_open(argv[1], 0), n = 0, r; while ((r = hx_read(f, data + n, sizeof(data) - n)) > 0) n += r;
    static bios_rom rom; if (bios_rom_init(&rom, data, n) != 0) { say("no rom %d\n", n); return 1; }
    memcpy(host_font, data + 0x100020, sizeof(host_font) - 0x20);
    if (gfx_init(&rom) != 0) return 1;
    if (argv[2][0] == 'v') { /* v0, v1...: radio_vis.c's list; v31:1:3 with controller A and its two cards around the blob (bits) */
        const char *p = strchr(argv[2], ':'), *c = p ? strchr(p + 1, ':') : NULL;
        survey_vis(&rom, atoi(argv[2] + 1), p ? atoi(p + 1) : 0, c ? atoi(c + 1) : 0);
    }
    else if (argv[2][0] == 'g') survey_globe();
    else if (argv[2][0] == 'l') survey_lights();
    else survey_one(&rom, argv[2][0] - '0', 120);
    return 0;
}
