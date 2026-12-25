/*
 * menu_shot: pictures of the front end's own screens (game list with 13 games and scrolled, case viewer, every page of Settings, date editor and
 * the windows) on a PC: the drawing functions of ui_bios.c (menu_extract.py), gfx.c and the renderer of ui_shot.c. Build and run: menu_shot.sh.
 * The games are made up.
 */
#define main ui_shot_main
#include "ui_shot.c"
#undef main

#include <bios_datetime.h>
#include <bios_page.h>
#include <backend/gd_item.h>
#include <backend/db_item.h>
#include <backend/gd_list.h>
#include "feature_badges.h"
#include "favorites.h"
#include "netprefs.h"
#include "ui_settings.h"
#include "ui_buttons.h"
#include "ui_popup.h"
#include "ui_list.h"

static blist glist;
static bcase gcase;
static bpage page;
static bdt dtedit;
static int about_open, credits_open, credits_top, quick_open, viewer_open, sel_opt;
static int have_meta = 1;
static uint8_t sf_sort[1];
enum { SORT_DEFAULT, SORT_NAME, SORT_DATE };
static uint32_t accent;
static uint32_t screen_accent(void) { return accent; }
static const bios_rom* g_rom;
static const char* sound_status(void) { return "Sound: BIOS driver"; }

/* ---- the games ---- */
static const char* const names[13] = {"Alpine Circuit", "Blue Harbor", "City Runner 2", "Deep Signal", "Echo Valley", "Four Kingdoms", "Galaxy Post", "Harvest Moonlight Festival Deluxe",
                                      "Iron Pilots", "Jungle Tempo", "Kite Fighters", "Lantern Quest", "Metro Drift"};
static gd_item games[13];
static db_item meta_one = {4, 8, ACCESORIES_JUMP_PACK | ACCESORIES_VGA | ACCESORIES_RACING_WHEEL, 3, GENRE_RACING, 0, 0,
                           "Race across the mountains in all kinds of weather, alone or with up to four friends, and unlock faster cars and harder roads."};
static int cursor;
const gd_item* uil_item(int i) { return i >= 0 && i < 13 ? &games[i] : NULL; }
int uil_cursor(void) { return cursor; }
int favorites_is(const gd_item* g) { return g == &games[2] || g == &games[5]; }
int uil_count(void) { return 13; }
int uil_is_folder(const gd_item* g) { return 0; }
int uil_disc_total(const gd_item* g) { return gd_item_disc_total(g->disc); }
int uil_disc_index(void) { return 0; }
int db_get_meta(const char* id, struct db_item** out) { *out = &meta_one; return 0; }
int serial_is_pal(const char* s) { return 1; }
void list_view_get(list_view* v) { memset(v, 0, sizeof(*v)); }
static int case_bind(void* user, const char* tag) { return 0; }

/* ---- Settings ---- */
static void draw_viewer(void);
#include "menu_extract.inc"
#define SET_ROWS ((int)(sizeof(set_rows) / sizeof(set_rows[0])) - 2) /* without the Internet screen's */
static int set_value(int i) { const char* l = set_rows[i].label; return !strcmp(l, "Language") ? 1 : !strcmp(l, "Clock") ? 1 : !strcmp(l, "Screensaver") ? 4 : !strcmp(l, "Multi-disc games") ? 1 : !strcmp(l, "Recently played") ? 2 : !strcmp(l, "Serial VMU") ? 1 : !strcmp(l, "Online features") ? 2 : !strcmp(l, "Music button") ? 1 : 0; }
static int shown[40], nshown, editing;
static int R(int i) { return i >= 1000 ? i - 1000 : shown[i]; }
static void tab(int t) { page.tab = t; nshown = 0; for (int i = 0; i < SET_ROWS; i++) if (!strcmp(set_rows[i].group, groups[t].name)) shown[nshown++] = i; bpage_set_rows(&page, nshown); }
int uis_group_icon(int g) { return groups[g].icon; }
const char* uis_group_name(int g) { return groups[g].name; }
const char* uis_group_help(int g) { return groups[g].help; }
int uis_editing(void) { return editing; }
int uis_starred(int i) { const int n = set_rows[R(i)].id; return n == 17 || n == 18 || n == 2 || n == 29; }
const char* uis_label(int i) { return set_rows[R(i)].label; }
const char* uis_help(int i) { return set_rows[R(i)].help; }
const char* uis_value(int i) { i = R(i); return !strcmp(set_rows[i].label, "Date and time") ? "12-24 17:45" : set_rows[i].names ? set_rows[i].names[set_value(i)] : ""; }
int uis_choice_count(int i) { return set_rows[R(i)].n; }

/* ---- a frame ---- */
static enum { GAMES, SETTINGS, DATETIME } scr;
static void (*over)(void);
static const char* opt_name(int i) { return ((const char*[]){"Start game", "Disc", "Favorite", "Game information", "Use cheats", "Exit to BIOS"})[i]; }
static const char* game_name(int i) { return names[i * 2 % 13]; }
static const char* vmu_name(int i) { return ((const char*[]){"Set as Serial VMU", "Serial VMU Off", "Load a Serial VMU save"})[i]; }
static const char* none_name(int i) { return "None on the SD card"; }
static int vmu_dim(int i) { return i == 0; }
static const char* opt_value(int i, int* step) { *step = 1; return i == 1 ? "1 of 2" : i == 2 ? "On" : NULL; }
static void o_options(void) { draw_popup(names[cursor], NULL, "A: Choose  B: Back", UP_NARROW, 6, sel_opt, opt_name, opt_value, NULL); }
static void o_recent(void) { draw_popup("Recently played", NULL, "A: Start  Y: Remove  X: Clear  B: Back", UP_WIDE, 13, sel_opt, game_name, NULL, NULL); }
static void o_favorites(void) { draw_popup("Favorites", NULL, "A: Start  Y: Remove  B: Back", UP_WIDE, 5, sel_opt, game_name, NULL, NULL); }
static void o_quick(void) { draw_quick(); }
static void o_view(void) { draw_popup("View", NULL, "A: Choose  B: Back", UP_NARROW, 5, sel_opt, viewmenu_name, viewmenu_value, NULL); }

static const char* save_name(int i) { return ((const char*[]){"Alpine Circuit  S1  2026-12-20", "Alpine Circuit  S2  2026-12-02", "Four Kingdoms  S1  2026-11-28", "Lantern Quest  S1  2026-10-03"})[i % 4]; }
static void o_vmu(void) { accent = BMENU_ACCENT_FILE; draw_popup("VMU A1", "Serial VMU", "A: Choose  B: Back", UP_NARROW, 3, sel_opt, vmu_name, NULL, vmu_dim); }
static void o_browse(void) { accent = BMENU_ACCENT_FILE; draw_popup("Serial VMU saves", NULL, "A: Copy to A1  B: Back", UP_WIDE, 11, sel_opt, save_name, NULL, NULL); }
static void o_browse0(void) { accent = BMENU_ACCENT_FILE; draw_popup("Serial VMU saves", NULL, "B: Back", UP_WIDE, 1, -1, none_name, NULL, NULL); }

static void go(int n) {
    while (n--) {
        skip = n > 0; clock_us += 16683;
        bmenu_update(&menu);
        uint32_t t, b; dcbg_gradient(&menu.bg, &t, &b); bg_palette_apply(back_colour, dark, &t, &b); vs_ground(0, &t, &b);
        bscene_set_background_tint(bg_palette_wave_tint(dark)); bscene_set_background_recoloured(back_colour != 0); gfx_set_wave_recolour(back_colour, bg_palette_recolour); gfx_set_dark(dark);
        gfx_set_autosort(1); menu.hw_autosort = 1;
        vs_tick(0); gfx_set_ground_far(vs_background());
        if (scr == GAMES) {
            accent = BMENU_ACCENT_PLAY; bcase_step(&gcase);
            blist_set_cursor(&glist, cursor); glist.side = !viewer_open;
            glist.disc_number = gd_item_disc_total(games[cursor].disc) > 1;
            for (int s = 0; s < glist.slots; s++) { const int r = blist_row_in_slot(&glist, s); char line[64]; snprintf(line, sizeof(line), r < 0 ? "" : "%.24s", r < 0 ? "" : names[r]); gfx_set_label((uint16_t)BLIST_TEXT_ID(s), line); }
            blist_sync(&glist);
        } else if (scr == SETTINGS || scr == DATETIME) { accent = BMENU_ACCENT_SETTINGS; settings_sync(); }
        gfx_begin_frame(t, b);
        gfx_text_front_only(over == draw_win && win.lines >= WINDOW_LARGE);
        vs_draw_waves(&menu.bg, 0, gfx_sink());
        if (vs_background()) vs_draw(0, gfx_sink());
        scr == GAMES ? draw_games() : draw_settings(); if (scr == DATETIME) draw_datetime();
        if (over) { gfx_text_front_only(0); over(); }
        gfx_end_frame();
    }
}
static void lines(int kind, const char* title, const char* const* t) { /* "*text": a choice */
    win_begin(kind, title);
    for (; *t; t++) **t == '*' ? win_choice(*t + 1, 0) : **t == '+' ? win_add(win.rows - 1, *t + 1) : win_text(*t);
    over = draw_win;
}
#define LINES(kind, title, ...) lines(kind, title, (const char*[]){__VA_ARGS__, NULL})

int main(int argc, char** argv) {
    static uint8_t data[BIOS_ROM_SIZE];
    FILE* f = fopen(argv[1], "rb");
    size_t n = fread(data, 1, sizeof(data), f);
    static bios_rom rom;
    const char* d = argv[2];
    assert(argc > 2 && bios_rom_init(&rom, data, n) == 0);
    g_rom = &rom;
    memcpy(host_font, data + 0x100020, sizeof(host_font) - 0x20);
    vbuf = aligned_alloc(32, 1 << 20); frags = calloc(640 * 480, sizeof(*frags)); frag_n = calloc(640 * 480, 1);
    for (int i = 0; i < 13; i++) { strcpy(games[i].name, names[i]); sprintf(games[i].product, "T%04dN", 100 + i); strcpy(games[i].disc, i == 5 ? "1/2" : "1/1"); strcpy(games[i].date, "20001114"); strcpy(games[i].region, i % 3 ? "E" : "JUE"); strcpy(games[i].type, "game"); }
    gfx_init(&rom);
    bmenu_init(&menu, &rom, NULL);
    vs_set_scene(&menu.scene);
    bcase_init(&gcase); bcase_show(&gcase, BMODEL_CASE_PAL, "T-1", 1);
    blist_open(&glist, &menu, UIL_VISIBLE, 13); glist.side = 1;
    go(90); shot(d, "list_top");
    cursor = 5; go(60); shot(d, "list_two_discs");
    cursor = 12; go(60); shot(d, "list_scrolled");
    cursor = 5; sel_opt = 1; over = o_options; go(30); shot(d, "list_options");
    over = o_recent; sel_opt = 10; go(3); shot(d, "list_recent"); over = o_favorites; sel_opt = 1; go(3); shot(d, "list_favorites"); over = o_view; sel_opt = 3; go(3); shot(d, "list_view");
    LINES(WIN_EXIT, "Exit to BIOS", "*Create/Restore Serial VMU", "+  + Mount disc + Exit to BIOS", "*Create/Restore Serial VMU", "+  + Exit to BIOS", "*Mount disc + Exit to BIOS", "*Exit to BIOS", "*Close", "", "Region and VGA patching are not applied", "when launching games from the BIOS. Select", "\"Disc Image Options\" in GD MENU Card", "Manager to patch instead.");
    go(3); shot(d, "list_exit");
    LINES(WIN_CHEATS, "Use cheats", "*Launch selected disc with CodeBreaker", "*Close"); go(3); shot(d, "win_cheats");
    LINES(WIN_RECENT_REMOVE, "Remove entry", "Four Kingdoms", "", "Remove this entry from the", "Recently Played list?", "", "*Yes", "*No"); go(3); shot(d, "win_remove");
    LINES(WIN_WARN_CLOCK, "Clock sync", "Flashrom's system settings storage", "is full.", "", "Exit to BIOS and set the date/time", "once to free space.", "", "VMU Clock Sync, Online Clock Sync,", "and Clock Checkpoint Extender", "will work again.", "", "If you chose not to perform this", "action, all openMenu clock sync", "features will be non-functional.", "", "*Exit to BIOS", "*Close"); go(3); shot(d, "win_clock_full");
    LINES(WIN_EXIT, "Serial VMU", "No VMU in Port A Socket 1.", "", "Select a VMU for this backup.", "", "*Port A - Socket 1: None", "*           Socket 2: Jump Pack", "*Port B - Socket 1: VMU <", "*           Socket 2: None", "", "*Use selected", "*Skip for now (ask again on next boot)", "*Skip entirely"); go(3); shot(d, "win_serial_pick");
    LINES(WIN_EXIT, "Serial VMU", "Select a Serial VMU slot to restore.", "", "*Slot 1 (2026-12-20 21:14:08)", "+before the last boss", "*Slot 2 (2026-12-02 19:40:51)", "+all cars", "*Slot 3 (2026-11-28 22:05:33)", "+second player", "*Slot 4 (EMPTY)", "+(no description)", "*Slot 5 (EMPTY)", "+(no description)", "", "*Launch without Serial VMU restore/backup", "*Cancel launch"); go(3); shot(d, "win_serial_slots");
    LINES(WIN_EXIT, "Serial VMU", "Restoring Serial VMU...", "", "Block 96 / 256 (48 KB)"); go(3); shot(d, "win_serial_busy"); over = NULL;
    viewer_open = 1; go(60); shot(d, "viewer"); viewer_open = 0;
    scr = SETTINGS; bpage_open_tabs(&page, &menu, UIS_GROUPS);
    for (int g = 0; g < UIS_GROUPS; g++) { char name[32]; tab(g); page.on_tabs = 1; go(25); snprintf(name, sizeof(name), "settings_tab_%s", groups[g].name); shot(d, name); }
    tab(3); page.on_tabs = 0; bpage_set_cursor(&page, nshown - 1); go(20); shot(d, "settings_scrolled");
    tab(2); bpage_set_cursor(&page, 1); go(20); shot(d, "settings_row"); editing = 1; go(20); shot(d, "settings_change"); editing = 0;
    tab(4); bpage_set_cursor(&page, 0); go(20); shot(d, "settings_two_lines"); page.on_tabs = 1; page.back_selected = 1; go(20); shot(d, "settings_back"); page.back_selected = 0; page.on_tabs = 0;
    for (int i = 0; i < SET_ROWS; i++) { const int n = set_rows[i].id; if (n == 17 || n == 18 || n == 2 || n == 29) quick_rows[quick_n++] = 1000 + i; }
    quick_sel = 1; over = o_quick; go(3); shot(d, "quick"); quick_n = 0; go(3); shot(d, "quick_empty"); over = NULL;
    LINES(WIN_SAVELOAD, "Save and load settings", "*Port A - Socket 1: VMU (loaded)", "*Port B - Socket 1: VM2 (old v7)", "*Serial SD card (saved)", "", "*Close"); go(3); shot(d, "win_saveload");
    LINES(WIN_SAVELOAD_DO, "Port A - Socket 1", "*Save to selected", "*Load from selected", "*Close"); go(3); shot(d, "win_saveload_do"); 
    accent = BMENU_ACCENT_FILE; sel_opt = 2; over = o_vmu; go(3); shot(d, "file_vmu"); over = o_browse; sel_opt = 2; go(3); shot(d, "file_browse"); over = o_browse0; go(3); shot(d, "file_browse_none"); over = NULL;
    tab(0); about_open = 1; go(20); shot(d, "settings_about"); about_open = 0;
    credits_open = 1; go(5); shot(d, "credits"); credits_top = CREDITS_N - CREDITS_ROWS; go(5); shot(d, "credits_end"); credits_open = 0;
    dark = 1; go(20); shot(d, "settings_dark"); over = o_quick; quick_n = 4; go(3); shot(d, "quick_dark"); over = NULL; dark = 0; for (back_colour = 0; back_colour < BG_PALETTE_COUNT; back_colour++) { char name[32]; go(20); snprintf(name, sizeof(name), "colour_%d", back_colour); shot(d, name); } back_colour = 0;
    scr = DATETIME; accent = BMENU_ACCENT_SETTINGS; tab(1); page.on_tabs = 0; bdt_init(&dtedit, 2, 2026, 12, 25, 17, 45); bdt_move(&dtedit, 1); go(40); shot(d, "datetime");
    return 0;
}
