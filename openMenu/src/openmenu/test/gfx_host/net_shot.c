/*
 * net_shot: the Internet sheet (ui_internet.c, slid as ui_bios.c's draw_sheet does) in pictures, with made-up players, games, events and
 * chats. The renderer and the stand-ins for the console are ui_shot.c's.
 *
 *   cd openMenu/src && sh openmenu/test/gfx_host/net_shot.sh <dc_boot.bin> <folder>
 */
#define main ui_shot_main
#include "ui_shot.c"
#undef main

#include <openmenu_settings.h>
#include <time.h>

#include "backend/db_list.h"
#include "backend/dc99_chat.h"
#include "backend/dcnow_fetch.h"
#include "backend/events_fetch.h"
#include "backend/gd_item.h"
#include "backend/kosnet_post.h"
#include "backend/lb_fetch.h"
#include "backend/net_test.h"
#include "backend/netsel.h"
#include "backend/news_fetch.h"
#include "backend/online_games.h"
#include "backend/picolink.h"
#include "ui_internet.h"

static uint8_t zero[4];
uint8_t *sf_dcnow_vmu = zero, *sf_dcnow_refresh = zero;

static const char* const who[] = {"blaskkaffe", "SonicFan99", "Ryo_H", "mrneo240", "PSO_Rico", "DCdave", "ulala5", "Gum", "BeatJSR", "vyse", "aika_", "Zelkin", "taxi_axel", "ChuChuRob"};
static const char* const what[] = {"Phantasy Star Online Ver.2", "Quake III Arena", "Chu Chu Rocket!", "", "Phantasy Star Online Ver.2", "Toy Racer", "Starlancer", "", "Quake III Arena", "4x4 Evolution", "Phantasy Star Online Ver.2", "Bomberman Online", "Toy Racer", "Chu Chu Rocket!"};
static const char* const card[] = {"4x4 Evolution", "Alien Front Online", "Bomberman Online", "Chu Chu Rocket!", "Daytona USA 2001", "Dreamkey 3.0", "Outtrigger", "Phantasy Star Online Ver.2", "Planet Ring", "Planetweb 3.0", "Quake III Arena", "Starlancer", "Toy Racer", "Unreal Tournament", "Worms World Party"};
static const char* const where_at[][2] = {{"SE", "Europe/Stockholm"}, {"US", ""}, {"JP", "Asia/Tokyo"}, {"US", "America/Chicago"}, {"BR", "America/Sao_Paulo"}, {"GB", ""}, {"", ""}, {"DE", "Europe/Berlin"}, {"", ""}, {"US", "America/New_York"}, {"FR", ""}, {"US", "America/Los_Angeles"}, {"", ""}, {"AU", "Australia/Sydney"}};
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))
static gd_item items[N(card)];

void clock_get(int* y, int* mo, int* d, int* h, int* mi) { *y = 2026, *mo = 12, *d = 23, *h = 21, *mi = 38; }
uint64_t timer_ms_gettime64(void) { return clock_us / 1000; }
int db_get_meta(const char* id, struct db_item** item) { return -1; }
int list_all_count(void) { return N(card); }
const gd_item* list_all_item(int i) { return &items[i]; }
int online_games_players(const gd_item* g) { int n = 0; for (int i = 0; cs.state == DCNOW_CONN_ONLINE && i < N(what); i++) n += !strcmp(g->name, what[i]); return n; }
const gd_item* online_games_find(const char* t) { for (int i = 0; i < N(card); i++) if (!strcmp(card[i], t)) return &items[i]; return NULL; }
void online_apply_prefs(void) {}
void launch_disc(const gd_item* g) {}
int input_from_keyboard(void) { return 0; }
int input_keyboard_present(void) { return 0; }
int input_typed_ascii(void) { return 0; }

int dcnow_conn_isp(dcnow_isp_t* o) { return 0; }
void dcnow_read_isp(dcnow_isp_t* o) { memset(o, 0, sizeof(*o)); }
int dcnow_conn_start(dcnow_device_t d, const dcnow_isp_t* i) { return 0; }
void dcnow_conn_cancel(void) {}
void dcnow_conn_disconnect(void) {}
dcnow_device_t dcnow_detect_device(void) { return DCNOW_DEV_W5500; }
int dcnow_detect_device_async(dcnow_device_t* out) { *out = DCNOW_DEV_W5500; return 1; }
dcnow_device_t dcnow_device_hint(void) { return DCNOW_DEV_W5500; }
const char* dcnow_device_short_name(dcnow_device_t d) { return "W5500"; }
const char* netsel_setting_name(int s) { return "Auto"; }

void dcnow_fetch_start(void) {}
void dcnow_fetch_poll(dcnow_fetch_status_t* o) { memset(o, 0, sizeof(*o)); if (cs.state == DCNOW_CONN_ONLINE) o->list_valid = 1, o->generation = 1, o->state = DCNOW_FETCH_DONE, o->online_total = o->player_count = N(who); }
int dcnow_fetch_copy(dcnow_player_t* o, int max) { for (int i = 0; i < N(who); i++) { memset(&o[i], 0, sizeof(o[i])); strcpy(o[i].name, who[i]); strcpy(o[i].title, what[i]); strcpy(o[i].network, i % 3 ? "DCNow!" : "DCNET"); strcpy(o[i].country, where_at[i][0]); strcpy(o[i].zone, where_at[i][1]); } return N(who); }
int dcnow_fetch_copy_games(dcnet_game_t* o, int max) { return 0; }

void events_fetch_start(void) {}
void events_fetch_abort(void) {}
void events_fetch_poll(events_status_t* o) { memset(o, 0, sizeof(*o)); if (cs.state == DCNOW_CONN_ONLINE) o->state = EVENTS_DONE, o->generation = 1; }
int events_fetch_copy(event_item_t* o, int max) {
    static const event_item_t e[] = {{"Quake III Arena night", "Wed 23 Dec 21:00", "DreamcastLive", "2026-12-23 21:00"}, {"Phantasy Star Online: Christmas quest run", "Thu 24 Dec 20:00", "Sega Online Discord", "2026-12-24 20:00"}, {"Toy Racer cup", "Fri 25 Dec 19:00", "DC99", "2026-12-25 19:00"}, {"Bomberman Online party", "Sat 26 Dec 21:00", "DreamcastLive", "2026-12-26 21:00"}, {"Chu Chu Rocket! 4 players", "Sun 27 Dec 18:00", "DC99", "2026-12-27 18:00"}, {"4x4 Evolution crossplay with the PC version", "Tue 29 Dec 21:00", "DreamcastLive", "2026-12-29 21:00"}, {"Starlancer co-op", "Wed 30 Dec 21:00", "DC99", "2026-12-30 21:00"}};
    memcpy(o, e, sizeof(e)); return N(e);
}
void news_fetch_start(void) {}
void news_fetch_abort(void) {}
void news_fetch_poll(news_status_t* o) { memset(o, 0, sizeof(*o)); if (cs.state == DCNOW_CONN_ONLINE) o->state = NEWS_DONE, o->generation = 1; }
int news_fetch_copy(news_item_t* o, int max) { memset(o, 0, sizeof(*o) * 2); strcpy(o[0].title, "A server is back online"); strcpy(o[0].when, "20 Dec 2026"); strcpy(o[0].body, "The lobby works again after the move to a new machine. Old accounts are kept, scores start from zero."); strcpy(o[1].title, "Winter tournament"); strcpy(o[1].when, "12 Dec 2026"); return 2; }
static const lb_source_t board = {"Toy Racer", "Best laps", "", ""};
int lb_source_count(void) { return 1; }
const lb_source_t* lb_source(int i) { return &board; }
static int lb_boards = 1;
void lb_fetch_start(int s) { lb_boards++; }
void lb_fetch_abort(void) {}
void lb_fetch_poll(lb_status_t* o) { memset(o, 0, sizeof(*o)); o->state = LB_DONE; o->generation = lb_boards; o->count = 11; }
static const lb_line_t scores[] = {{{"Coast track"}, 1, LB_HEAD}, {{"", "Name", "Time", "Car"}, 4, LB_COLS}, {{"1", "Ryo_H", "0:41.22", "Red racer"}, 4, LB_ROW}, {{"2", "vyse", "0:41.90", "Blue racer"}, 4, LB_ROW}, {{"3", "PSO_Rico", "0:42.03", "Van"}, 4, LB_ROW},
    {{"City track"}, 1, LB_HEAD}, {{"", "Name", "Time", "Car"}, 4, LB_COLS}, {{"1", "blaskkaffe", "0:55.10", "Van"}, 4, LB_ROW}, {{"2", "Gum", "0:55.47", "Red racer"}, 4, LB_ROW}, {{"3", "DCdave", "0:56.00", "Truck"}, 4, LB_ROW}, {{"4", "vyse", "0:56.32", "Van"}, 4, LB_ROW}};
int lb_fetch_copy(lb_line_t* o, int max) { memcpy(o, scores, sizeof(scores)); return N(scores); }

void dc99_kosnet_start(void) {}
void dc99_irc_start(const char* n, const char* p) {}
int dc99_irc_send(const char* t) { return 0; }
void dc99_irc_stop(void) {}
void online_stop_requests(void) {}
void dc99_chat_stop(void) {}
static const dc99_row_t talk[] = {{"vyse joined", DC99_ROW_SYS}, {"Ryo_H: anyone up for Quake tonight?", DC99_ROW_MSG}, {"DCdave: yes, at nine", DC99_ROW_MSG}, {"PSO_Rico: is the ship 3 lobby full again", DC99_ROW_MSG}, {"vyse: two places left", DC99_ROW_MSG}, {"blaskkaffe: coming", DC99_ROW_SELF}, {"Gum: see you there", DC99_ROW_MSG}};
void dc99_chat_status(int w, dc99_chat_status_t* o) { memset(o, 0, sizeof(*o)); if (cs.state == DCNOW_CONN_ONLINE) o->state = DC99_CHAT_ON, o->generation = 1, o->rows = N(talk); }
int dc99_chat_copy(int w, dc99_row_t* o, int max) { if (cs.state != DCNOW_CONN_ONLINE) return 0; memcpy(o, talk, sizeof(talk)); return N(talk); }
int kosnet_tls_available(void) { return 1; }
void kosnet_login(const char* u, const char* p) {}
int kosnet_post(const char* t) { return 0; }
void kosnet_logout(void) {}
void kosnet_post_status(kosnet_post_status_t* o) { memset(o, 0, sizeof(*o)); }
void kosnet_post_stop(void) {}
void net_test_start(int b, int o) {}
int net_test_running(void) { return 0; }
int net_test_lines(nt_line_t* o, int max) { return 0; }
void picolink_probe(void) {}
void picolink_select(int d) {}
void picolink_scan(void) {}
void picolink_join(int i, const char* n, const char* p) {}
void picolink_status(picolink_status_t* o) { memset(o, 0, sizeof(*o)); }
void picolink_stop(void) {}

static const char* const net_rows[][2] = {{"Auto-Connect", "On"}, {"Player list refresh", "1 minute"}, {"Players on the VMU", "Off"}, {"Online time sync", "UTC+8"}};
int uis_net_first(void) { return 0; }
int uis_net_count(void) { return N(net_rows); }
const char* uis_label(int r) { return net_rows[r][0]; }
const char* uis_value(int r) { return net_rows[r][1]; }
const char* uis_help(int r) { return ""; }
void uis_change(int r, int d) {}
int uis_commit(void) { return 0; }
int uis_dark(void) { return dark; }

/* ---- the sheet, as in ui_bios.c ---- */
static bmenu net;
static void net_frames(int n, float down) { /* down: 0..1 */
    const float dy = down * UIN_SHEET_H;
    while (n--) {
        skip = n > 0; clock_us += 16683;
        bmenu_update(&menu); bmenu_update(&net); uin_sync();
        uint32_t t, b; dcbg_gradient(&menu.bg, &t, &b); bg_palette_apply(back_colour, dark, &t, &b);
        menu.scene.header_bar_argb = net.scene.header_bar_argb = dark ? bg_palette_bar_dark() : 0; gfx_set_dark(dark);
        gfx_set_autosort(1); menu.hw_autosort = net.hw_autosort = 1;
        gfx_begin_frame(t, b);
        bvm_obj* bar = bvm_find(&menu.vm, BMENU_ID_HEADER);
        if (down < 1) {
            vs_draw_waves(&menu.bg, 0, gfx_sink());
            bar->flags |= BVM_F_HIDE; bmenu_draw_objects(&menu, gfx_sink()); bar->flags &= ~(uint32_t)BVM_F_HIDE;
            gfx_set_on_top(GFX_TOP_POPUP);
        }
        gfx_set_shift_y(dy - UIN_SHEET_H);
        gfx_rect(-120, 0, 880, UIN_SHEET_H + 100, 0.0027f, dark ? 0xFF000000u | bg_palette_bar_dark() : 0xFFB4B1B4u);
        gfx_rect(-120, UIN_SHEET_H - 1, 880, 1, 0.0028f, 0x30000000u);
        uin_draw();
        gfx_set_shift_y(dy);
        menu.scene.parts = BSCENE_PART_ALL; bscene_draw_object(&menu.scene, bar, gfx_sink());
        gfx_logo_badge();
        gfx_set_shift_y(0); gfx_set_on_top(GFX_TOP_NONE);
        gfx_end_frame();
        gfx_stats gs; gfx_stats_take(&gs); most = gs.vertices > most ? gs.vertices : most;
    }
}
static void net_press(const char* keys) {
    for (; *keys; keys++) { assert(!uin_handle(*keys == 'U' ? BTN_UP : *keys == 'D' ? BTN_DOWN : *keys == 'L' ? BTN_LEFT : *keys == 'R' ? BTN_RIGHT : *keys == 'A' ? BTN_A : *keys == 'B' ? BTN_B : *keys == 'Y' ? BTN_Y : BTN_X)); net_frames(1, 1); }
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
    for (int i = 0; i < N(card); i++) { strcpy(items[i].name, card[i]); snprintf(items[i].product, 12, "T%05d", i); strcpy(items[i].type, i == 5 || i == 9 ? "other" : "game"); strcpy(items[i].disc, "1/1"); items[i].slot_num = i + 2; }
    if (getenv("REGION")) host_region = (unsigned char)atoi(getenv("REGION")); /* 1 America, 2 Europe; LOGO_MODE 0, 1 Now!, 2 CNET */
    gfx_init(&rom);
    bmenu_init(&menu, &rom, NULL);
    bmenu_init(&net, &rom, NULL);
    uin_set_meta(1);
    static const char* const icons[] = {"Play", "File", "Music", "Settings"};
    bmenu_show_main(&menu, 0);
    for (int i = 0; i < 4; i++) gfx_set_label((uint16_t)BMENU_ID_ICON(i), icons[i]);
    gfx_set_label(BMENU_ID_HEADER, "23/12/2026 21:38");
    where = MAIN; frames(90); shot(argv[2], "n0_main");
    cs.state = DCNOW_CONN_ONLINE;
    gfx_load_logo_texts();
    gfx_set_logo_mode(getenv("LOGO_MODE") ? atoi(getenv("LOGO_MODE")) : 1);
    uin_open(&net);
    net_frames(20, 0.3f); shot(argv[2], "n1_sliding");
    net_frames(1, 0.75f); shot(argv[2], "n2_sliding");
    if (argc > 3) { /* a third argument: the slide frame by frame, for a film */
        for (int i = 0; i <= 26; i++) { const float r = 1 - i / 26.0f; char name[40]; net_frames(1, 1 - r * r * r); snprintf(name, sizeof(name), "slide_%02d", i); shot(argv[2], name); }
    }
    net_frames(30, 1); shot(argv[2], "n3_online");
    net_press("D"); net_frames(2, 1); shot(argv[2], "n3_games"); net_press("U");
    net_press("A"); net_frames(120, 1); shot(argv[2], "n4_players");
    net_press("DDDDDDDDDDDD"); net_frames(120, 1); shot(argv[2], "n4_players_scrolled");
    net_press("BDA"); net_frames(2, 1); shot(argv[2], "n4_games");
    
    net_press("BDA"); net_frames(2, 1); shot(argv[2], "n4_next_event");
    net_press("BDA"); net_frames(2, 1); shot(argv[2], "n4_boards");
    net_press("A"); net_frames(2, 1); shot(argv[2], "n4_board"); net_press("B");
    net_press("BR"); net_frames(2, 1); shot(argv[2], "n5_play");
    net_press("DDDDDDDDDDDDD"); net_frames(2, 1); shot(argv[2], "n5_play_scrolled");
    net_press("R"); net_frames(2, 1); shot(argv[2], "n6_events");
    net_press("DDDDDD"); net_frames(2, 1); shot(argv[2], "n6_events_scrolled");
    net_press("A"); net_frames(2, 1); shot(argv[2], "n6_event_open");
    net_press("BX"); net_frames(2, 1); shot(argv[2], "n6_news");
    net_press("R"); net_frames(2, 1); shot(argv[2], "n7_chat");
    net_press("X"); net_frames(2, 1); shot(argv[2], "n7_kosnet"); net_press("X");
    net_press("Y"); net_frames(2, 1); shot(argv[2], "n7_keyboard");
    net_press("B"); net_frames(2, 1);
    net_press("R");
    net_frames(200, 1); shot(argv[2], "n8_settings");
    np_set_serial(0, 6); net_press("DD"); net_frames(2, 1); shot(argv[2], "n8_serial_auto");
    net_press("AAAAA"); net_frames(200, 1); shot(argv[2], "n8_serial_fixed"); np_set_serial(0, 0);
    net_press("DADDDDDDD"); net_frames(2, 1); shot(argv[2], "n8_isp");
    net_press("UUUUUUAADA"); net_frames(2, 1); shot(argv[2], "n8_address"); net_press("BB");
    net_press("DA"); net_frames(30, 1); shot(argv[2], "n8_test"); net_press("BUUUU");
    net_press("DDDDDDDDDDDD"); net_frames(2, 1); shot(argv[2], "n8_settings_scrolled");
    net_press("LLLL"); dark = 1; cs.state = DCNOW_CONN_FAILED; cs.count = 2; strcpy(cs.lines[0], "Connection failed."); strcpy(cs.lines[1], "No answer from the DreamPi"); net_frames(20, 1); shot(argv[2], "n9_dark_failed");
    assert(uin_handle(BTN_START) == 1);
    net_frames(1, 0.5f); shot(argv[2], "n9_dark_closing");
    printf("%u vertices at most\n", most);
    return 0;
}
