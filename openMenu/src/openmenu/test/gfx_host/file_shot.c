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
#include <pad_kind.h>
/* the list of the SD card, with a folder of this PC as the card */
#include "sd_saves.h"
#include "ui_sdcard.h"
#include <stdbool.h>
static int sd_asked;
void uif_open_sd(const char* path, int img_) { sd_asked = 1; (void)path; (void)img_; }
int uif_sd_state(void) { return sd_asked; }
bool savefile_sd_available(void) { return true; }
void svmu_title(const char* serial, char* out, size_t size) { snprintf(out, size, "%s", !strcmp(serial, "MK-51000") ? "Sonic Adventure" : !strcmp(serial, "MK-51035") ? "Crazy Taxi" : serial); }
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
        if (usd_is_open()) {
            usd_draw(&menu.scene);
        }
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
    demo_cards[4].status = BFS_CARD_READY, demo_cards[4].colour = 0xFFFFFFFFu, memcpy(demo_cards[4].icon, demo_cards[2].icon, sizeof(demo_cards[4].icon)), demo_cards[4].total_blocks = 200, demo_cards[4].free_blocks = 3, demo_cards[4].files = demo_files[1];
    fs.sd = 1;
    demo_cards[BFS_SD] = demo_cards[0], demo_cards[BFS_SD].colour = 0xFF4A5470u, demo_cards[BFS_SD].total_blocks = 0;
    bfs_mono_icon(sds_picture(), 0xF225, demo_cards[BFS_SD].icon);
    ufw_open();
    bfs_open(&fs);
    go(40, 0);
    shot(d, "g0_grid");
    static const char* const devs[] = {"mouse", "keyboard", "gun", "fishing", "maracas", "wheel", "arcade", "twin stick", "train", "flight stick", "mouse", "arcade", "keyboard", "keyboard", "keyboard"};
    for (int k = 0; k < 15; k += 3) { /* the devices, the standard controller at A */
        char kind[PAD_KIND_MAX], name[8];
        fs.ports = 15;
        for (int i = 0; i < 3; i++) {
            bfs_set_pad_name(&fs, i + 1, pad_kind_name(0, devs[k + i], kind));
            bfs_set_pad_model(&fs, i + 1, pad_kind_model(kind));
        }
        go(3, 0);
        snprintf(name, sizeof(name), "p%d", k >= 9 ? k / 3 + 1 : k / 3);
        shot(d, name);
        if (k == 0 || k == 12) {
            keys("URR"), shot(d, k ? "p6_selected" : "p3_selected"), keys("LLD");
        }
    }
    bfs_set_slot_model(&fs, 1, BMODEL_ACC_RUMBLE), bfs_set_slot_model(&fs, 6, BMODEL_ACC_MIC), bfs_set_slot_model(&fs, 7, BMODEL_ACC_RUMBLE);
    bfs_set_slot_model(&fs, 0, BMODEL_ACC_MIC); /* a card is there: it stays the card */
    go(3, 0), shot(d, "p7_slots");
    fs.region = 0, keys("D"), go(7, 0), shot(d, "p8_rumble_jp");
    fs.region = 2, keys("U"), keys("D"), go(7, 0), shot(d, "p8_rumble_eu");
    fs.region = 1, keys("U"), keys("D"), go(7, 0), shot(d, "p8_rumble");
    bfs_set_slot_fx(&fs, 1, &(bfs_slot_fx){1, 1.0f, 1.0f, 1.0f}), go(1, 0), shot(d, "p8_shaking"), bfs_set_slot_fx(&fs, 1, NULL);
    keys("URRR"), go(7, 0), shot(d, "p9_mic");
    bfs_set_slot_note(&fs, BFS_NOTE_RECORDING), bfs_set_slot_fx(&fs, 6, &(bfs_slot_fx){1, 0.0f, 1.0f, 1.9f}), go(3, 0), shot(d, "p9_recording");
    bfs_set_slot_note(&fs, BFS_NOTE_PLAYING), bfs_set_slot_fx(&fs, 6, &(bfs_slot_fx){1, 0.0f, 1.35f, 1.0f}), go(3, 0), shot(d, "p9_playing");
    bfs_set_slot_note(&fs, 0), bfs_set_slot_fx(&fs, 6, NULL), keys("LLL");
    for (int i = 0; i < 8; i++) bfs_set_slot_model(&fs, i, 0);
    fs.ports = 1;
    if (system("rm -rf " SDS_ROOT "; mkdir -p " SDS_ROOT "/OPENMENU/VMU " SDS_ROOT "/OPENMENU/SAVES/MK-51000 " SDS_ROOT "/OPENMENU/SAVES/MK-51035 " SDS_ROOT "/MUSIC " SDS_ROOT "/Backups; cd " SDS_ROOT
               "; head -c 131072 /dev/zero > MYCARD.VMU; cp MYCARD.VMU OPENMENU/SAVES/MK-51000/SLOT1.VMU; head -c 1056 /dev/zero > SONIC.DCI; cp SONIC.DCI CRAZY.DCI; head -c 3000000 /dev/zero > game.bin;"
               "head -c 40000 /dev/zero > readme.txt; for i in 1 2 3 4 5; do head -c 9000 /dev/zero > OPENMENU/OPTION$i.CFG; done; touch -d 2026-12-20 MYCARD.VMU OPENMENU/SAVES/MK-51000/SLOT1.VMU")) return 1;
    usd_open(); go(4, 0); shot(d, "g1_sd");
    for (int i = 0; i < 8; i++) usd_handle(BTN_DOWN);
    go(4, 0); shot(d, "g2_sd_end");
    *usd_row() = 2, usd_handle(BTN_A); go(2, 0); shot(d, "g3_games");
    usd_handle(BTN_DOWN), usd_handle(BTN_A); go(2, 0); shot(d, "g4_game");
    usd_handle(BTN_A); go(2, 0); shot(d, "g5_reading");
    sd_asked = 0, usd_step();
    bfs_open_sd(&fs); go(80, 0); shot(d, "g6_saves");
    keys("RA"); shot(d, "g7_save"); keys("A"); shot(d, "g8_to"); keys("B");
    for (int i = 0; i < 12 && fs.b_cursor; i++) keys("L");
    keys("A"); shot(d, "g9_all"); keys("B"); go(100, BFS_KEY_B); go(60, 0);
    for (int i = 0; i < 3 && fs.g_cursor; i++) keys("L");
    go(60, BFS_KEY_A);
    shot(d, "f0_card");
    keys("RRA"); shot(d, "f1_files");
    keys("A"); shot(d, "f2_cards");
    keys("DDD"); shot(d, "f2_cards_full");
    keys("UUU"); keys("A");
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
