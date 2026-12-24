/*
 * case_shot: the CD cases on a turntable, every model from twelve sides, sorted as the console does (each pixel) and as Flycast's default renderer
 * does (a triangle at a time): a case must look the same in both. Build and run: case_shot.sh <dc_boot.bin> <folder>.
 */
#define main ui_shot_main
#include "ui_shot.c"
#undef main

int main(int argc, char** argv) {
    static uint8_t data[BIOS_ROM_SIZE];
    FILE* f = fopen(argv[1], "rb");
    size_t n = fread(data, 1, sizeof(data), f);
    static bios_rom rom;
    assert(argc > 2 && bios_rom_init(&rom, data, n) == 0);
    memcpy(host_font, data + 0x100020, sizeof(host_font) - 0x20);
    vbuf = aligned_alloc(32, 1 << 20); frags = calloc(640 * 480, sizeof(*frags)); frag_n = calloc(640 * 480, 1);
    gfx_init(&rom);
    bmenu_init(&menu, &rom, NULL);
    static const int models[10] = {BMODEL_CASE_WHITE, BMODEL_CASE_DARK, BMODEL_CASE_PAL, BMODEL_CASE_CLEAR_WHITE, BMODEL_CASE_CLEAR_BLACK, BMODEL_CASE_WHITE_DOUBLE,
                                   BMODEL_CASE_DARK_DOUBLE, BMODEL_CASE_PAL_DOUBLE, BMODEL_CASE_CLEAR_WHITE_DOUBLE, BMODEL_CASE_CLEAR_BLACK_DOUBLE};
    static const char* const names[10] = {"white", "dark", "pal", "clearwhite", "clearblack", "white2", "dark2", "pal2", "clearwhite2", "clearblack2"};
    static const float pose[12][2] = {{0, 0}, {12, 28}, {-12, -28}, {10, 60}, {25, 85}, {-30, 40}, {10, 120}, {0, 180}, {-15, 215}, {15, 270}, {-20, 300}, {50, 335}};
    for (int m = 0; m < 10; m++) for (int big = 0; big < 2; big++) for (by_triangle = 0; by_triangle < 2; by_triangle++) for (int fr = 0; fr < 3; fr++) {
        skip = 0; clock_us += 16683;
        gfx_model_bind_title("Turntable Test Game", "T-1");
        gfx_set_autosort(1); menu.hw_autosort = 1;
        gfx_begin_frame(0xFFA8C4D0u, 0xFF4C66B8u);
        bcase_init(&cd_case); bcase_show(&cd_case, models[m], "T-1", 1);
        gfx_stats gs; gfx_stats_take(&gs);
        for (int i = big ? 2 * (big - 1) : 0; i < (big ? 2 : 12); i++) {
            const float rot[3] = {pose[big ? (i ? 3 : 2) : i][0], pose[big ? (i ? 3 : 2) : i][1], 0};
            big ? bcase_draw_posed(&cd_case, &menu.scene, 170 + 310 * i, 240, 250, rot, NULL, NULL, &near_case)
                : bcase_draw_posed(&cd_case, &menu.scene, 80 + 160 * (i & 3), 80 + 160 * (i / 4), 110, rot, NULL, NULL, &near_case);
        }
        gfx_end_frame(); gfx_stats_take(&gs);
        if (fr < 2) continue; /* the pictures are made one a frame */
        char name[60]; snprintf(name, sizeof(name), "case_%s%s_%s", names[m], big ? "_big" : "", by_triangle ? "tri" : "pix"); shot(argv[2], name);
        if (!big && !by_triangle) printf("%-14s %4u vertices for 12 cases\n", names[m], gs.vertices);
    }
    return 0;
}
