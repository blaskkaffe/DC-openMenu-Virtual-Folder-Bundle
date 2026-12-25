/*
 * file_shot: pictures of the File screen's windows (ui_filewin.c) on a PC, over the real File screen with the demo cards of bios_preview.c.
 * Build and run: file_shot.sh.
 */
#define main ui_shot_main
#include "ui_shot.c"
#undef main

#include <bios_filescr.h>
#include <bios_surface.h>
#include <bios_text.h>
#include "ui_filewin.h"
#include "demo_cards.inc"

static bfs fs;

static void
go(int n, int key) {
    while (n--) {
        skip = n > 0;
        clock_us += 16683;
        if (key) {
            bfs_key(&fs, key);
            key = 0;
        }
        bmenu_update(&menu);
        bfs_update(&fs);
        uint32_t t, b;
        dcbg_gradient(&menu.bg, &t, &b);
        gfx_set_autosort(1);
        menu.hw_autosort = 1;
        gfx_begin_frame(t, b);
        vs_draw_waves(&menu.bg, 0, gfx_sink());
        bfs_draw(&fs, gfx_sink());
        ufw_draw(&fs, &menu.scene);
        gfx_end_frame();
    }
}

static void
keys(const char* k) {
    static const char* const all = "UDLRABXY";
    for (; *k; k++) {
        go(8, (int)(strchr(all, *k) - all) + 1);
    }
}

int
main(int argc, char** argv) {
    static uint8_t data[BIOS_ROM_SIZE];
    static bios_rom rom;
    FILE* f = fopen(argv[1], "rb");
    size_t n = fread(data, 1, sizeof(data), f);
    const char* d = argv[2];
    assert(argc > 2 && bios_rom_init(&rom, data, n) == 0);
    memcpy(host_font, data + 0x100020, sizeof(host_font) - 0x20);
    vbuf = aligned_alloc(32, 1 << 20);
    frags = calloc(640 * 480, sizeof(*frags));
    frag_n = calloc(640 * 480, 1);
    gfx_init(&rom);
    bmenu_init(&menu, &rom, NULL);
    vs_set_scene(&menu.scene);
    bfs_init(&fs, &menu, NULL, demo_cards);
    fs.app_windows = 1;
    demo_fill(&rom);
    demo_cards[4].status = BFS_CARD_READY, demo_cards[4].total_blocks = 200, demo_cards[4].free_blocks = 3, demo_cards[4].files = demo_files[1];
    ufw_open();
    bfs_open(&fs);
    go(40, 0);
    go(60, BFS_KEY_A);
    shot(d, "f0_card");
    keys("RRA"); shot(d, "f1_files");
    keys("A"); shot(d, "f2_cards");
    keys("DD"); shot(d, "f2_cards_full");
    keys("UU"); keys("A");
    fs.op.progress = 400;
    go(2, 0); shot(d, "f3_copying");
    fs.op.done = 1; go(30, 0); shot(d, "f4_copied");
    go(30, BFS_KEY_A);
    keys("ADA"); shot(d, "f5_delete"); keys("B");
    for (int i = 0; i < 12 && !demo_cards[0].files[fs.order[fs.b_cursor - 2]].protect; i++) keys("R");
    keys("A"); shot(d, "f6_protected"); keys("B");
    fs.marked[0] = fs.marked[1] = 1; keys("A"); shot(d, "f6_several"); keys("B");
    for (int i = 0; i < 9 && fs.b_cursor; i++) keys("L");
    keys("A"); shot(d, "f7_menu");
    keys("UUA"); shot(d, "f8_size"); keys("B");
    keys("ADA"); shot(d, "f9_erase");
    return 0;
}
