/*
 * BIOS-style menu on the PVR, see ui_bios.h.
 */
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>
#include <string.h>

#include <arch/timer.h>
#include <dc/maple/controller.h>
#include <dc/pvr.h>
#include <dc/video.h>

#include <bios_audio.h>
#include "bench.h"
#include "backend/bgm.h"
#include "backend/dcnow_net.h"
#include "backend/radio.h"
#include "backend/serial_port.h"
#include "dbglog.h"
#include "serial_log.h"
#include "qr.h"
#include <bios_case.h>
#include <bios_menu.h>
#include <bios_models.h>
#include <bios_datetime.h>
#include <bios_list.h>
#include <bios_page.h>
#include <backend/db_list.h>
#include <kos/fs.h>
#include <kos/thread.h>

#include "clock.h"
#include "clock_math.h"
#include <bios_surface.h>
#include "gfx.h"
#include "favorites.h"
#include "netprefs.h"
#include "history.h"
#include "input.h"
#include "launch.h"
#include "vm2/vm2_api.h"
#include "serial_vmu.h"
#include "serial_region.h"
#include "sound.h"
#include <openmenu_savefile.h>
#include <openmenu_settings.h>

#include "online.h"
#include "ui_bios.h"
#include "ui_internet.h"
#include <backend/gd_list.h>

#include "ui_ctrl.h"
#include "ui_files.h"
#include "vmu_art.h"
#include <bios_cdplayer.h>
#include "ui_list.h"
#include "ui_buttons.h"
#include "ui_radio.h"
#include "visuals.h"
#include "bg_palette.h"
#include "ui_settings.h"
#include "video.h"
#include "feature_badges.h"

typedef enum { SCREEN_MAIN, SCREEN_GAMES, SCREEN_SETTINGS, SCREEN_DATETIME, SCREEN_FILE, SCREEN_MUSIC, SCREEN_INTERNET, SCREEN_RADIO, SCREEN_CTRL } screen_t;

/* The BIOS runs its logic at a fixed 60 steps per second and catches up when a frame takes
 * longer; the animations were written for that rate. */
#define STEPS_PER_SECOND 60
#define MAX_STEPS_PER_FRAME 4
/* Trace lines for hunting a hang (build with -DOM_TRACE_LOG). printf goes out on the serial port at 115200 baud and waits for
 * it: a 60 character line costs about 5 ms, a dropped frame each time. */
#ifdef OM_TRACE_LOG
#define OM_TRACE(...) printf(__VA_ARGS__)
#else
#define OM_TRACE(...) ((void)0)
#endif

enum { ICON_PLAY, ICON_FILE, ICON_MUSIC, ICON_SETTINGS };

#ifndef GFX_MAIN_AUTOSORT
#define GFX_MAIN_AUTOSORT 1
#endif

static bmenu menu; /* (defined here for set_icon_labels; the same object further down) */

static const char* const icon_names[BMENU_ICONS] = {"Play", "File", "Music", "Settings"};

/* The main menu's icon labels. Music opens the web radio or the CD player (uis_radio()); the Internet has no icon: START pulls it down. */
static void
set_icon_labels(void) {
    for (int i = 0; i < BMENU_ICONS; i++) {
        gfx_set_label((uint16_t)BMENU_ID_ICON(i), icon_names[i]);
    }
}

#define NOTICE_FRAMES 150

/* Start-up fade (decompile: gui_init 0x8C0101E0, main_menu_update 0x8C020BA0, fade_step_bg_colors 0x8C021620):
 * the background, and the border of the picture, start as one flat colour, the word the boot code left at 0x8C000060
 * with every channel limited to 0xC0 (gui_init reads exactly that). The first frame creates nothing, the second creates
 * the icons, the third the captions, and from the fourth frame on the fade runs one step per frame, 32 steps, to the
 * gradient (border to black). */
#define FADE_STEPS 32
#define FADE_HOLD_STEPS 3
#define BOOT_COLOR_ADDR 0x8C000060u
static int fade_step = -FADE_HOLD_STEPS;
static uint32_t start_color = 0xFF000000u;

static uint32_t
read_boot_color(void) {
    uint32_t v = *(volatile uint32_t*)BOOT_COLOR_ADDR;
    uint32_t r = (v >> 16) & 0xFF, g = (v >> 8) & 0xFF, b = v & 0xFF;
    r = r > 0xC0 ? 0xC0 : r;
    g = g > 0xC0 ? 0xC0 : g;
    b = b > 0xC0 ? 0xC0 : b;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}
#define START_COLOR start_color

static uint32_t
blend_color(uint32_t from, uint32_t to, int t) {
    uint32_t out = 0xFF000000u;
    for (int sh = 0; sh <= 16; sh += 8) {
        int a = (int)((from >> sh) & 0xFF);
        int b = (int)((to >> sh) & 0xFF);
        out |= (uint32_t)(a + (b - a) * t / FADE_STEPS) << sh;
    }
    return out;
}

/* Layout in the safe area (about 5% of the picture is cropped by many TVs and scalers) */
#define PANEL_X 48.0f
#define PANEL_Y 56.0f
#define PANEL_W 544.0f
#define TITLE_Y 60.0f
#define ROWS_Y 96.0f
#define TEXT_X 64.0f
#define STATUS_Y 432.0f
#define NOTICE_Y_MAIN 404.0f
#define NOTICE_Y_PANEL 424.0f
#define FPS_Y 376.0f

static screen_t screen;
static bpage page;
static blist glist;                 /* the game list screen */
static int have_meta;               /* META.DAT loaded: players, VMU blocks */
static bcdplayer cdp;                 /* the Music screen: the BIOS CD player, its buttons do nothing yet */
static bdt dtedit;                    /* the date and time editor */
static int about_open;                /* the About box over the settings */
static int credits_open;              /* the Credits box over the settings */
static int credits_top;               /* its first line shown */
static int saved_page_cursor, saved_page_top;
static const bios_rom* g_rom;
static mouse_t pointer;
static int files_over; /* the pointer is over something of the File screen that a click can pick */

/* x of the pointer on the 640 px picture (16:9 squeezes the picture: undo that) */
static float
pointer_screen_x(void) {
    float ux = (float)pointer.x;
    return sf_aspect[0] == ASPECT_WIDE ? 320.0f + (ux - 320.0f) / 0.75f : ux;
}
static int quick_open;         /* quick settings are down or on their way */
static int games_opened;  /* the game browser has been opened once (last game restored) */
static int recent_open;   /* recently played popup (also the favorites list: popup_favorites) */
static int popup_favorites; /* that popup shows the favorites, not the recently played games */
static int recent_row;
static int options_open;  /* the game options popup (X) */
static int options_row;
static void draw_options(void);
static int notice_frames;
static char fps_text[40];
static int show_debug; /* the fps / timing overlay and its log page: no longer switched on from the main menu (always 0) */
static uint64_t build_us_sum;
static uint64_t phase_us[3]; /* begin frame, background, everything else drawn (summed per second) */
static uint64_t sync_us_sum;
static char perf_text[3][64]; /* the debug overlay's second and third line */
static const char* notice_text;
static int report_built;
static int report_page; /* 0 off, 1 the table of the debug log, 2 the QR code with the same numbers */
static dbglog_sample last_sample;

static char status_line[64];
static char logo_line[64]; /* logo mode, link state, network and the letters made, in the X debug overlay */

/* The logo at the left of the bar follows the connection: the plain logo, "Now!" behind it on Dreamcast Now!, "DCNET" on DCNET.
 * While connecting it stays the plain logo. Every frame. */
static void
update_logo_mode(void) {
    online_header oh;
    online_header_get(&oh);
    int mode = !oh.shown ? 0 : oh.state != 2 ? 0 : oh.network == 2 ? 2 : 1;
#ifdef OM_NO_LOGO_MODES /* test build: the header logo never changes */
    mode = 0;
#endif
    static int last_mode = -1;
    if (mode != last_mode) { /* why the logo is what it is: shown, link state (0 none 1 connecting 2 online 3 failed), DreamPi network */
        printf("OM logo: mode %d (shown %d, state %d, network %d)\n", mode, oh.shown, oh.state, oh.network);
        last_mode = mode;
    }
    snprintf(logo_line, sizeof(logo_line), "logo %d  link %d  net %d  letters %d", mode, oh.state, oh.network, gfx_logo_texts_loaded());
    gfx_set_logo_mode(mode);
}

/* The BIOS shows the date and time in the header bar, in its own small antialiased font (fx_debug_hex_text
 * 0x8C021FC0): the header's 256x32 text surface, from (40, 16). Format of format_datetime_string 0x8C01BAE0 for the
 * console's date order; the console's clock holds local time. */
static void
update_clock(void) {
    char text[24];
    char counts[24] = "";
    int y, mo, d, h, mi;
    clock_get(&y, &mo, &d, &h, &mi);
    /* as the BIOS; the time zone for .beat comes from Online time sync (Off: not known, no beats) */
    clock_header_text(text, sizeof(text), ((volatile uint8_t*)0x8C000078)[5] /* the BIOS language */,
                      (*(volatile uint8_t*)0x8C000072 & 0xF) == 2 /* a PAL console */, sf_clock[0] == CLOCK_12HOUR, uis_beat(), y, mo, d, h, mi,
                      online_time_sync_minutes(sf_online_time_sync[0]), sf_online_time_sync[0] != ONLINE_TIME_SYNC_OFF);
    if (sf_clock[0] == CLOCK_OFF) { /* the shared Clock setting (openMenu 1.7.1's): Off hides the clock; the player counts stay */
        text[0] = 0;
    }
    /* The row above the clock (same font): the players per network while online (no lamp: the text says it) */
    online_header oh;
    online_header_get(&oh);
    if (oh.shown && oh.state == 2 && oh.players >= 0) {
        snprintf(counts, sizeof(counts), "DCNow! %d DCNet %d", oh.dcnow, oh.dcnet);
    }

    char key[64];
    int dark = uis_dark();
    snprintf(key, sizeof(key), "%s|%s|%d", text, counts, dark);
    static char shown[64];
    static uint32_t shown_serial;
    bsurf* s = bsurf_get(BMENU_ID_HEADER, 256, 32);
    if (s && (strcmp(shown, key) != 0 || s->serial != shown_serial)) {
        bsurf_clear(s);
        bsurf_clock_light(dark); /* white on the dark bar */
        bsurf_clock_text(s, 40, 16, text);
        if (counts[0]) {
            int text_w = (int)strlen(counts) * 11;
            int right = 40 + (int)(text[0] ? strlen(text) : 16) * 11; /* the clock's right edge (where it would be when it is off) */
            bsurf_clock_text(s, right - text_w, 0, counts);
        }
        strcpy(shown, key);
        shown_serial = s->serial;
    } else if (!s) {
        gfx_set_label(BMENU_ID_HEADER, text);
    }
}

static void
show_notice(const char* text) {
    notice_text = text;
    notice_frames = NOTICE_FRAMES;
}

static int viewer_open; /* the case viewer is open (defined with it, further down) */
static int svmu_active(void); /* the Serial VMU popup, further down */
static void draw_vmu_menu(void);
static void open_exit_menu(const gd_item* g);
static void open_cheats(const gd_item* g);
static void open_recent_confirm(int all);
static void open_saveload(void);
static int win_open(void);
static int win_lines(void);
static void draw_win(void);
static void draw_svmu(void);

/* ---- Game list -------------------------------------------------------------------------- */

#define INFO_X 438.0f
#define INFO_W 182.0f
#define ART_SIZE 140.0f

/* Fit the lines of the right panel: `text` cut at spaces into lines of at most `width` characters. */
static int
wrap_text(const char* text, int width, char out[][20], int max_lines) {
    int lines = 0;
    const char* p = text;
    while (*p && lines < max_lines) {
        while (*p == ' ') p++;
        int len = (int)strlen(p);
        int take = len <= width ? len : width;
        if (len > width) {
            int cut = take;
            while (cut > 0 && p[cut] != ' ') cut--;
            if (cut > 0) take = cut;
        }
        memcpy(out[lines], p, (size_t)take);
        out[lines][take] = '\0';
        p += take;
        lines++;
        if (lines == max_lines && *p) {
            int n = (int)strlen(out[lines - 1]);
            if (n > width - 2) n = width - 2;
            strcpy(out[lines - 1] + n, "..");
        }
    }
    return lines;
}

/* Scrolling of a long selected title: wait, scroll to the end, wait, start over. */
#define MARQUEE_HOLD 60  /* frames at each end */
#define MARQUEE_PX_PER_FRAME 1
#define TITLE_WINDOW 300       /* pixels available for a title */

static const gd_item* marquee_item;
static int marquee_frame;

/* Region of the console, as the BIOS stores it: 2 is Europe (PAL). */
static int
console_is_pal(void) {
    return (*(volatile uint8_t*)0x8C000072 & 0xF) == 2;
}

/* The CD case of the selected game (right panel): flies in from the side the selection came from. */
static bcase gcase;
static int gcase_prev_cursor = -1;
static const gd_item* gcase_prev_item;

/* The titles of the games the cases show, for their spines: the new case's and the one flying out (both are drawn while they fly) */
static char case_title[64], case_title_old[64];
static char case_tag[16], case_tag_old[16];

/* a sink that takes nothing (models built at start-up without their pictures) */
static void
nothing_tri(void* user, const bscene_vtx v[3], bscene_texref tex) {
    (void)user;
    (void)v;
    (void)tex;
}

static void
case_bind(void* user, const char* tag) {
    (void)user;
    gfx_model_bind_front(tag);
    gfx_model_bind_title(!strcmp(tag, case_tag) || strcmp(tag, case_tag_old) ? case_title : case_title_old, tag);
}

/* the case about to be shown: the one shown so far becomes the old one */
static void
case_titles_shift(const char* title, const char* tag) {
    memcpy(case_title_old, case_title, sizeof(case_title));
    memcpy(case_tag_old, case_tag, sizeof(case_tag));
    snprintf(case_title, sizeof(case_title), "%s", title);
    snprintf(case_tag, sizeof(case_tag), "%s", tag);
}

/* A new case waits for its box art (at most CASE_ART_WAIT frames), so its front does not pop in after it has
 * arrived; the pictures of the next and previous games are read ahead while the cursor rests. */
#define CASE_ART_WAIT 10
static int case_wait;
/* CASES.INI on the menu disc (written by the Card Manager): one line per game, "PRODUCT=style size", e.g. "T-9003N=clearwhite double";
 * either word may be left out or be "auto" */
typedef struct case_choice {
    char product[12];
    char style[12];
    char size[8];
} case_choice;
static case_choice* case_choices;
static int case_choice_count;

static void
case_choices_load(const char* path) {
    file_t f = fs_open(path, O_RDONLY);
    if (f == FILEHND_INVALID) {
        return;
    }
    const int len = (int)fs_total(f);
    char* buf = len > 0 && len < 512 * 1024 ? malloc((size_t)len + 1) : NULL;
    if (!buf || fs_read(f, buf, (size_t)len) != len) {
        free(buf);
        fs_close(f);
        return;
    }
    fs_close(f);
    buf[len] = 0;
    int lines = 1;
    for (int i = 0; i < len; i++) {
        lines += buf[i] == '\n';
    }
    case_choices = calloc((size_t)lines, sizeof(case_choice));
    for (char* line = buf; case_choices && line && *line;) {
        char* next = strchr(line, '\n');
        if (next) {
            *next++ = 0;
        }
        char* eq = strchr(line, '=');
        if (eq && line[0] != ';' && line[0] != '#' && line[0] != '[') {
            *eq = 0;
            case_choice* c = &case_choices[case_choice_count];
            char words[2][16] = {{0}};
            sscanf(eq + 1, "%15s %15s", words[0], words[1]);
            for (int w = 0; w < 2; w++) {
                if (!strcasecmp(words[w], "single") || !strcasecmp(words[w], "double")) {
                    snprintf(c->size, sizeof(c->size), "%s", words[w]);
                } else if (words[w][0] && strcasecmp(words[w], "auto")) {
                    snprintf(c->style, sizeof(c->style), "%s", words[w]);
                }
            }
            snprintf(c->product, sizeof(c->product), "%s", line);
            for (char* e = c->product + strlen(c->product); e > c->product && (e[-1] == ' ' || e[-1] == '\r'); ) {
                *--e = 0;
            }
            if (c->product[0] && (c->style[0] || c->size[0])) {
                case_choice_count++;
            }
        }
        line = next;
    }
    free(buf);
}

/* two product numbers alike when their letters and digits are (T-9003N, T9003N, t9003n) */
static int
case_product_eq(const char* a, const char* b) {
    for (;;) {
        while (*a && !isalnum((unsigned char)*a)) {
            a++;
        }
        while (*b && !isalnum((unsigned char)*b)) {
            b++;
        }
        if (!*a || !*b) {
            return !*a && !*b;
        }
        if (toupper((unsigned char)*a++) != toupper((unsigned char)*b++)) {
            return 0;
        }
    }
}

static const case_choice*
case_choice_of(const char* product) {
    for (int i = 0; product && product[0] && i < case_choice_count; i++) {
        if (case_product_eq(case_choices[i].product, product)) {
            return &case_choices[i];
        }
    }
    return NULL;
}

static int case_auto; /* the shown case is a US one whose clear style (black or white tray) the box art's band still has to pick */

static void
case_prefetch(int cursor) {
    static const int ahead[] = {1, -1, 2, -2};
    for (unsigned i = 0; i < sizeof(ahead) / sizeof(ahead[0]); i++) {
        int row = cursor + ahead[i];
        if (row < 0 || row >= uil_count()) {
            continue;
        }
        const gd_item* it = uil_item(row);
        if (it && !uil_is_folder(it) && it->product[0]) {
            gfx_art_prefetch(it->product, 1);
        }
    }
}

static void
case_update(void) {
    int cursor = uil_cursor();
    const gd_item* cur = uil_count() > 0 ? uil_item(cursor) : NULL;
    if (cursor != gcase_prev_cursor || cur != gcase_prev_item) {
        int ready = !cur || uil_is_folder(cur) || gfx_art_prefetch(cur->product, 1);
        if (!ready && case_wait < CASE_ART_WAIT) {
            case_wait++; /* the old case stays a little longer */
            bcase_step(&gcase);
            return;
        }
        case_wait = 0;
        int dir = cursor >= gcase_prev_cursor ? 1 : -1;
        if (cur && !uil_is_folder(cur)) {
            /* by region: PAL the blue Dreamcast case; America (U, also a J-U-E disc) the clear case with the black tray (casestyle=clearwhite
             * for the white tray with the colour logo); Japan only the white case. Homebrew and applications (no serial, a serial of only
             * zeros, a disc of type other, a browser disc) the black case. The game's casestyle= in OPENMENU.INI picks another one: white,
             * dark (black, ribbed), clearwhite, clearblack, pal */
            const int us = strchr(cur->region, 'U') != NULL;
            int app = !cur->product[0] || !strcmp(cur->type, "other") || uin_is_browser(cur->name);
            if (!app) {
                const char* c = cur->product;
                while (*c && (*c < '1' || *c > '9')) {
                    c++;
                }
                app = !*c; /* T-0000A, 000000, HOMEBREW: no real product number */
            }
            int model = app ? BMODEL_CASE_DARK : serial_is_pal(cur->product) ? BMODEL_CASE_PAL : us ? BMODEL_CASE_CLEAR_BLACK : BMODEL_CASE_WHITE;
            /* a US game: the clear case whose inner label matches the cover's band, black or white (seen when the box art is
             * there; it may still come, see below) */
            case_auto = !app && !serial_is_pal(cur->product) && us;
            if (case_auto && gfx_art_front_band(cur->product) == 1) {
                model = BMODEL_CASE_CLEAR_WHITE;
            }
            /* the case chosen for the game: N.casestyle= / N.casesize= in OPENMENU.INI first, then CASES.INI by product (the Card
             * Manager's), then the above; a double case for two discs or more */
            const char* want_style = cur->casestyle;
            const char* want_size = cur->casesize;
            const case_choice* cc = case_choice_of(cur->product);
            if (!want_style[0] && cc) {
                want_style = cc->style;
            }
            if (!want_size[0] && cc) {
                want_size = cc->size;
            }
            static const struct { const char* name; int model; } styles[] = {{"white", BMODEL_CASE_WHITE}, {"dark", BMODEL_CASE_DARK},
                {"black", BMODEL_CASE_DARK}, {"clearwhite", BMODEL_CASE_CLEAR_WHITE}, {"clearblack", BMODEL_CASE_CLEAR_BLACK},
                {"pal", BMODEL_CASE_PAL}};
            for (size_t k = 0; k < sizeof(styles) / sizeof(styles[0]); k++) {
                if (!strcasecmp(want_style, styles[k].name)) {
                    model = styles[k].model;
                    case_auto = 0;
                }
            }
            const char* slash = strchr(cur->disc, '/');
            int dbl = slash && atoi(slash + 1) >= 2;
            if (!strcasecmp(want_size, "double")) {
                dbl = 1;
            } else if (!strcasecmp(want_size, "single")) {
                dbl = 0;
            }
            if (dbl) {
                model = bmodel_case_double(model);
            }
            case_titles_shift(cur->name, cur->product);
            bcase_show(&gcase, model, cur->product, dir);
        } else {
            case_auto = 0;
            case_titles_shift("", "");
            bcase_show(&gcase, -1, "", dir);
        }
        gcase_prev_cursor = cursor;
        gcase_prev_item = cur;
    } else {
        case_prefetch(cursor);
        if (case_auto && cur && gcase.cur.active) { /* the box art came after the case: its band picks the clear case now */
            const int band = gfx_art_front_band(cur->product);
            if (band >= 0) {
                const int m = band == 1 ? BMODEL_CASE_CLEAR_WHITE : BMODEL_CASE_CLEAR_BLACK;
                gcase.cur.model = bmodel_case_is_double(gcase.cur.model) ? bmodel_case_double(m) : m;
                case_auto = 0;
            }
        }
    }
    bcase_step(&gcase);
}

/* Row texts, disc pictures and the right panel's data for the frame about to be drawn. */
static void
games_sync(void) {
    char line[BPAGE_LABEL_MAX];
    case_update();
    blist_set_count(&glist, uil_count());
    blist_set_cursor(&glist, uil_cursor());
    glist.side = !viewer_open; /* the viewer keeps the list's old layout (its panel and BACK) */
    glist.pal_console = console_is_pal();
    glist.disc_number = 0;
    for (int s = 0; s < glist.slots; s++) {
        int row = blist_row_in_slot(&glist, s);
        const gd_item* item = row >= 0 ? uil_item(row) : NULL;
        line[0] = '\0';
        int multi = 0;
        if (item) {
            multi = !uil_is_folder(item) && uil_disc_total(item) > 1;
            size_t keep = 24;
            const char* mark = !uil_is_folder(item) && favorites_is(item) ? "* " : ""; /* a favorite starts with a star */
            if (row == uil_cursor()) {
                snprintf(line, sizeof(line), "%s%.41s", mark, item->name); /* the selected title scrolls if it is long */
            } else if (strlen(item->name) + strlen(mark) > keep) {
                snprintf(line, sizeof(line), "%s%.*s..", mark, (int)(keep - 2 - strlen(mark)), item->name);
            } else {
                snprintf(line, sizeof(line), "%s%s", mark, item->name);
            }
        }
        gfx_set_row_scroll(s, 0, 0);
        if (item && row == uil_cursor()) {
            int window = TITLE_WINDOW;
            int width = gfx_text_width(line);
            if (item != marquee_item) {
                marquee_item = item;
                marquee_frame = 0;
            }
            if (width > window) {
                int travel = width - window;
                int moving = travel / MARQUEE_PX_PER_FRAME;
                int t = marquee_frame % (2 * MARQUEE_HOLD + moving);
                int offset = t < MARQUEE_HOLD ? 0 : (t < MARQUEE_HOLD + moving ? (t - MARQUEE_HOLD) * MARQUEE_PX_PER_FRAME : travel);
                gfx_set_row_scroll(s, window, offset);
                marquee_frame++;
            }
        }
        if (multi && row == uil_cursor()) {
            glist.disc_number = uil_disc_index() + 1; /* 3D digits on the spinning CD */
        }
        gfx_set_label((uint16_t)BLIST_TEXT_ID(s), line);
        const char* serial = item && !uil_is_folder(item) ? item->product : "";
        gfx_art_bind_row(s, serial, serial[0] ? serial_is_pal(serial) : console_is_pal());
    }
    blist_sync(&glist);
    { /* resting on a game: its full case for the information screen (Y) is got ready meanwhile, a step a frame (the spine label,
       * the back cover), so opening Y makes nothing in its first frame */
        static int rest_cursor = -1, rest;
        const int c = uil_cursor();
        rest = c == rest_cursor ? rest + 1 : 0;
        rest_cursor = c;
        if (!viewer_open && rest > 20 && gcase.cur.active && case_tag[0]) {
            gfx_case_prepare(gcase.cur.model, case_tag, case_title);
        }
    }
}

/* The five buttons along the bottom (the CD player's, without their pictures) are the list's controls: X or Right from the
 * BACK marker moves the cursor there. From the left: Recent (the recently played popup), Favorites (the starred
 * games, a popup like Recent's; the Favorite row of the X popup stars a game; see favorites.c), Folders (back to the top of the
 * folder tree), Sort (A cycles A-Z, release year, SD card order; the same setting as Settings > Game order) and Group
 * (the other groups of the brief need metadata that is not there yet). */
#define LBTN_RECENT 0
#define LBTN_FAVORITES 1
#define LBTN_FOLDERS 2
#define LBTN_SORT 3
#define LBTN_GROUP 4
#define BUTTON_TEXT_W 80 /* pixels that fit on a button */

/* The sort modes in the order A cycles them, as sf_sort values: A-Z (SORT_DEFAULT), release year (SORT_DATE), SD order (SORT_NAME) */
static const uint8_t sort_cycle[3] = {SORT_DEFAULT, SORT_DATE, SORT_NAME};
static const char* const sort_long[3] = {"Sort A-Z", "Sort Year", "Sort SD"};
static const char* const sort_short[3] = {"A-Z", "Year", "SD order"};

static int
sort_index(void) {
    for (int i = 0; i < 3; i++) {
        if (sf_sort[0] == sort_cycle[i]) {
            return i;
        }
    }
    return 0; /* anything else (the other openMenu's sort modes) lists A-Z */
}

/* The text of button i: the long form if it fits on the button, else the short one. */
static const char*
button_text(int i) {
    const char* lng = "";
    const char* sht = "";
    switch (i) {
        case LBTN_RECENT: lng = sht = "Recent"; break;
        case LBTN_SORT: lng = sort_long[sort_index()]; sht = sort_short[sort_index()]; break;
        case LBTN_FAVORITES: lng = "Favorites"; sht = "Favs"; break;
        case LBTN_FOLDERS: lng = sht = "Folders"; break;
        case LBTN_GROUP: lng = "Group None"; sht = "Group"; break;
        default: break;
    }
    return gfx_text_width(lng) <= BUTTON_TEXT_W ? lng : sht;
}

/* The list-view button of the side layout shows the option last chosen from its menu (Recent, Favorites, Folders, the sort, Group). */
static int viewmenu_choice = LBTN_SORT;
static int viewmenu_open, viewmenu_row;
static const int viewmenu_order[5] = {LBTN_RECENT, LBTN_FAVORITES, LBTN_FOLDERS, LBTN_SORT, LBTN_GROUP};

static const char*
viewmenu_long(int lbtn) {
    switch (lbtn) {
        case LBTN_RECENT: return "Recent";
        case LBTN_FAVORITES: return "Favorites";
        case LBTN_FOLDERS: return "Folders";
        case LBTN_SORT: return sort_long[sort_index()];
        default: return "Group None";
    }
}

static const char*
viewmenu_name(int row) {
    return viewmenu_long(viewmenu_order[row]);
}

static void
draw_button_text(void) {
    if (glist.side) {
        const char* text = button_text(viewmenu_choice);
        float x, y;
        blist_button_center_px_l(&glist, 0, &x, &y);
        gfx_text(text, x - (float)gfx_text_width(text) / 2.0f, y - (float)GFX_LINE_H / 2.0f, 0.5f, 0xFFFFFFFFu, 1);
        return;
    }
    for (int i = 0; i < BLIST_BUTTONS; i++) {
        const char* text = button_text(i);
        if (text[0]) {
            float x, y;
            blist_button_center_px_l(&glist, i, &x, &y);
            gfx_text(text, x - (float)gfx_text_width(text) / 2.0f, y - (float)GFX_LINE_H / 2.0f, 0.5f, 0xFFFFFFFFu, 1);
        }
    }
}

/* Show the list again in the current order, in the folder it was in, with the cursor on the same game. */
static void
resort_list(void) {
    const gd_item* cur = uil_item(uil_cursor());
    list_view view;
    char path[LIST_FOLDER_PATH_MAX];
    list_view_get(&view);
    snprintf(path, sizeof(path), "%s", view.folder_path ? view.folder_path : "");
    list_set_folder_root();
    if (view.kind == LIST_VIEW_FOLDER && path[0]) {
        list_folder_enter_path(path);
    }
    uil_reset();
    if (cur && !uil_is_folder(cur)) {
        int row = list_index_of(cur);
        if (row >= 0) {
            uil_goto_real(row);
        }
    }
}

/* A on the Folders button: the top of the folder tree, with the cursor on the list again. */
static void
go_folders(void) {
    list_set_folder_root();
    uil_reset();
    glist.button = -1;
    int folders = 0;
    for (int i = 0; i < uil_count(); i++) {
        folders |= uil_is_folder(uil_item(i));
    }
    if (folders) {
        sound_sfx(BAUDIO_SFX_CONFIRM);
    } else {
        sound_sfx(BAUDIO_SFX_ERROR);
        show_notice("No folders on this card");
    }
}

/* A on the Sort button: the next order, kept in the save file like the Settings row. */
static void
cycle_sort(void) {
    sf_sort[0] = sort_cycle[(sort_index() + 1) % 3];
    resort_list();
    sound_sfx(BAUDIO_SFX_CONFIRM);
    if (uis_commit() != 0) {
        show_notice("Could not save settings");
    }
}

/* What we know of a game for the card under the case: the year of release and the region, then the disc (n/m) and the players
 * (offline, and "+Net" when the game plays online; the database has no count of online players). */
static int
game_info_lines(const gd_item* cur, char out[2][24]) {
    out[0][0] = out[1][0] = '\0';
    if (!cur || uil_is_folder(cur)) {
        return 0;
    }
    char year[8] = "";
    if (cur->date[0] >= '0' && cur->date[0] <= '9' && cur->date[3] >= '0' && cur->date[3] <= '9') {
        snprintf(year, sizeof(year), "%.4s", cur->date);
    }
    int nreg = 0;
    const char* reg = "";
    for (const char* r = cur->region; *r && r < cur->region + 3; r++) {
        nreg += *r == 'J' || *r == 'U' || *r == 'E';
        reg = *r == 'J' ? "Japan" : *r == 'U' ? "USA" : *r == 'E' ? "Europe" : reg;
    }
    if (nreg > 1) {
        reg = "World";
    } else if (nreg == 0) {
        reg = cur->product[0] && serial_is_pal(cur->product) ? "Europe" : "";
    }
    snprintf(out[0], sizeof(out[0]), "%s%s%s", year, year[0] && reg[0] ? " " : "", reg);
    int total = cur->product[0] ? gd_item_disc_total(cur->disc) : 1;
    int num = atoi(cur->disc);
    total = total > 0 ? total : 1;
    num = num > 0 && num <= total ? num : 1;
    int players = 0, net = 0;
    struct db_item* meta = NULL;
    if (have_meta && !db_get_meta(cur->product, &meta) && meta) {
        players = meta->num_players;
        net = db_item_connections(meta) != 0;
    }
    char p[12] = "";
    if (players) {
        snprintf(p, sizeof(p), " %dP%s", players, net ? "+Net" : "");
    } else if (net) {
        snprintf(p, sizeof(p), " Net");
    }
    snprintf(out[1], sizeof(out[1]), "Disc %d/%d%s", num, total, p);
    return 2;
}

/* The PVR sorts the translucent polygons by depth (autosort): our own panels lie at a fixed depth, and a model meant to
 * be seen in front of one goes through this sink, which brings it nearer. Scaling 1/w keeps the order of the model's
 * own polygons. */
#define PANE_Z 0.0028f
#define NEAR_SCALE 4.0f
#define SHEET_Z 0.0027f /* the Internet sheet: behind its window (0.0028) */

typedef struct {
    const bscene_sink* out;
} near_wrap;

static void
near_triangle(void* user, const bscene_vtx v[3], bscene_texref tex) {
    const near_wrap* w = (const near_wrap*)user;
    bscene_vtx n[3] = {v[0], v[1], v[2]};
    for (int i = 0; i < 3; i++) {
        n[i].invw *= NEAR_SCALE;
    }
    w->out->triangle(w->out->user, n, tex);
}

static void
near_text(void* user, const bvm_obj* o, float x, float y, float invw) {
    const near_wrap* w = (const near_wrap*)user;
    w->out->text(w->out->user, o, x, y, invw * NEAR_SCALE);
}

static const bscene_sink*
near_sink(const bscene_sink* out) {
    static near_wrap w;
    static bscene_sink s = {&w, near_triangle, near_text, NULL, NULL};
    w.out = out;
    return &s;
}

static void draw_viewer(void);
static int viewer_open;

/* The left side of the game list: a dark top row and a blue card with the case, as the File screen's (flat colours measured
 * from the BIOS: bar #4b5776 with a lighter top edge and a darker foot, card #5254b6 with a darker rim and a 3 px shadow). */
#define CARD_X 40.0f
#define CARD_Y 70.0f
#define CARD_W 186.0f
#define CARD_H (192.0f + BLIST_SIDE_DY)
#define SBAR_Y 24.0f
#define SBAR_H 38.0f

/* the title strip's look (also the strip of the feature icons: x, y, width, height) */
static void
draw_strip_bg(float x, float y, float w, float h) {
    const float z = PANE_Z;
    gfx_rrect(x, y, w, h, 8.0f, z, 0xFF404963u);
    gfx_rrect(x, y, w, h - 5.0f, 8.0f, z + 0.00004f, 0xFF4B5776u);
    gfx_rrect(x, y, w, 5.0f, 3.0f, z + 0.00008f, 0xFF5C688Cu);
    gfx_rect(x, y + 4.0f, w, h - 9.0f, z + 0.00008f, 0xFF4B5776u);
}

static float draw_feature_strip(const gd_item* cur, float x, float y, float w, int full);

static void
draw_side_card(const gd_item* cur) {
    char count[24];
    /* top row */
    draw_strip_bg(CARD_X, SBAR_Y, CARD_W, SBAR_H);
    {
        list_view view;
        list_view_get(&view);
        const char* name = "Games";
        char tail[12];
        if (view.kind == LIST_VIEW_FOLDER && view.folder_path && view.folder_path[0]) {
            const char* slash = strrchr(view.folder_path, '/');
            snprintf(tail, sizeof(tail), "%.9s", slash ? slash + 1 : view.folder_path);
            name = tail;
        }
        gfx_text(name, CARD_X + 10.0f, SBAR_Y + 3.0f, 0.5f, 0xFFFFFF00u, 1);
        snprintf(count, sizeof(count), "%d/%d", uil_cursor() + 1, uil_count());
        gfx_text(count, CARD_X + CARD_W - 8.0f - (float)gfx_text_width(count), SBAR_Y + 3.0f, 0.5f, 0xFFCCCCCCu, 1);
    }
    /* the card */
    bscene_draw_plate(&menu.scene, CARD_X, CARD_Y, CARD_W, CARD_H, -357.0f, gfx_sink()); /* the File screen's blue memory card plate */
    bcase_draw(&gcase, &menu.scene, CARD_X + CARD_W / 2.0f, CARD_Y + 8.0f + 58.0f + BLIST_SIDE_DY / 2.0f,
               118.0f * (1.0f + (float)BLIST_SIDE_CASE_PCT / 100.0f), case_bind, NULL,
               near_sink(gfx_sink()));
    if (cur && !uil_is_folder(cur)) {
        char info[2][24];
        int k = game_info_lines(cur, info);
        float y = CARD_Y + CARD_H - 4.0f - (float)k * (GFX_LINE_H - 8.0f);
        for (int i = 0; i < k; i++) {
            gfx_text(info[i], CARD_X + 10.0f, y, 0.5f, 0xFFCCCCCCu, 1);
            y += GFX_LINE_H - 8.0f;
        }
    } else if (cur) {
        gfx_text("Folder", CARD_X + 10.0f, CARD_Y + CARD_H - 30.0f, 0.5f, 0xFFFFFFFFu, 1);
    }
    draw_feature_strip(cur, CARD_X, CARD_Y + CARD_H + 4.0f, CARD_W, 0);
}

static void
draw_games(void) {
    if (viewer_open) {
        draw_viewer();
        return;
    }
    if (glist.side) { /* the list's field: the File screen's card grid frame (BIOS model 15) without its A to D tabs, its two lines around the selected game */
        const float lx = 40.0f + 196.5f, lw = blist_row_right_px() - 40.0f, ly = 24.0f, lh = 420.0f;
        float rtop, rh;
        blist_selected_row_px(&glist, &rtop, &rh);
        bscene_draw_frame(&menu.scene, lx, ly, lw, lh, rtop, rh, -355.5f, gfx_sink()); /* the rows are at -353.5: the frame stays behind them */
    }
    blist_draw(&glist, gfx_sink());
    if (uil_count() <= 0) {
        gfx_text("No games found.", 260.0f, 200.0f, 0.5f, 0xFFFFFFFFu, 1);
        return;
    }
    const gd_item* cur = uil_item(uil_cursor());
    draw_button_text();
    draw_side_card(cur);
}

/* ---- Case viewer (Y, or a click on the case): the game information screen. The case large on the right two thirds,
 * turned with the stick, Left/Right or by dragging with the mouse, zoomed with the triggers (L out, R in); a panel where
 * the rows start with the game's information (Up/Down scroll it); the BACK marker selected. A starts the game, B (or a
 * click on BACK) goes back to the list, X opens the game options, Y turns the case to face the viewer, and once it does,
 * over to its back (and back again). Turning and zooming ease towards where they are heading as the cases of the list
 * do. */
#define VIEW_PANE_X 40.0f /* where the rows start */
#define VIEW_PANE_W 190.0f
#define VIEW_CX 440.0f
#define VIEW_SIZE 300.0f
#define VIEW_ZOOM_MIN 0.5f
#define VIEW_ZOOM_MAX 2.2f
#define VIEW_EASE 0.26f /* bios_case EASE: the share of the remaining way covered per frame */
#define VIEW_DPAD_STEP 45.0f

static float viewer_rot[2], viewer_target[2]; /* degrees about x (up/down) and y (left/right) */
static int viewer_scroll;                     /* first information line shown */
static int viewer_lines_max;                  /* how far it can scroll (set while drawing) */
static float viewer_zoom = 1.0f, viewer_zoom_target = 1.0f;
static int drag_x, drag_y, dragging;

static void
viewer_reset(void) {
    viewer_rot[0] = viewer_rot[1] = viewer_target[0] = viewer_target[1] = 0.0f;
    viewer_zoom = viewer_zoom_target = 1.0f;
    dragging = 0;
    viewer_scroll = 0;
}

/* nearest whole turn (front) / half turn (back) to an angle */
static float
nearest_turn(float deg, float offset) {
    return floorf((deg - offset) / 360.0f + 0.5f) * 360.0f + offset;
}

/* Y: turned away from the front -> to the front; at the front -> on round to the back; at the back -> on round to the
 * front. "At" means where the case is heading, so a second press during the turn continues it. */
static void
viewer_flip(void) {
    float fx = nearest_turn(viewer_target[0], 0.0f);
    float front = nearest_turn(viewer_target[1], 0.0f);
    float back = nearest_turn(viewer_target[1], 180.0f);
    int upright = fabsf(viewer_target[0] - fx) < 1.0f;
    if (upright && fabsf(viewer_target[1] - front) < 1.0f) {
        viewer_target[1] = front + 180.0f;
    } else if (upright && fabsf(viewer_target[1] - back) < 1.0f) {
        viewer_target[1] = back + 180.0f;
    } else {
        viewer_target[0] = fx;
        viewer_target[1] = front;
    }
}

/* once per logic frame */
static void
viewer_step(void) {
    int jx, jy, lt, rt;
    input_analog(&jx, &jy, &lt, &rt);
    viewer_target[1] += (float)jx * 0.03f; /* full deflection: about 230 degrees a second */
    viewer_target[0] += (float)jy * 0.03f;
    viewer_zoom_target *= 1.0f + (float)(rt - lt) * (0.02f / 255.0f);
    viewer_zoom_target = viewer_zoom_target < VIEW_ZOOM_MIN ? VIEW_ZOOM_MIN
                                                            : (viewer_zoom_target > VIEW_ZOOM_MAX ? VIEW_ZOOM_MAX : viewer_zoom_target);
    for (int k = 0; k < 2; k++) {
        viewer_rot[k] += (viewer_target[k] - viewer_rot[k]) * VIEW_EASE;
    }
    viewer_zoom += (viewer_zoom_target - viewer_zoom) * VIEW_EASE;
}

/* once per frame: dragging with the left button held turns the case with the pointer */
static void
viewer_drag(const mouse_t* p) {
    if (!p->left) {
        dragging = 0;
        return;
    }
    if (dragging) {
        viewer_target[1] += (float)(p->x - drag_x) * 0.6f;
        viewer_target[0] += (float)(p->y - drag_y) * 0.6f;
    }
    dragging = 1;
    drag_x = p->x;
    drag_y = p->y;
}

/* The scrolling part of the information panel: genre, online, accessories and the description from META.DAT, cut into
 * lines that fit the panel at the small text size. Built once per game. */
#define INFO_SCALE 0.75f
#define INFO_LINE_H 21.0f
#define INFO_MAX_LINES 40
#define INFO_LINE_CHARS 40
static char info_lines[INFO_MAX_LINES][INFO_LINE_CHARS + 1];
static int info_count;
static const gd_item* info_item;

static void
info_add_text(const char* text, int width_px) {
    const char* p = text;
    while (*p && info_count < INFO_MAX_LINES) {
        while (*p == ' ') p++;
        if (*p == '\n' || *p == '\r') {
            p++;
            continue;
        }
        char line[INFO_LINE_CHARS + 1];
        int len = 0, last_space = -1;
        while (p[len] && p[len] != '\n' && p[len] != '\r' && len < INFO_LINE_CHARS) {
            line[len] = p[len];
            line[len + 1] = '\0';
            if ((float)gfx_text_width(line) * INFO_SCALE > (float)width_px) {
                break;
            }
            if (p[len] == ' ') last_space = len;
            len++;
        }
        if (p[len] && p[len] != '\n' && p[len] != '\r' && p[len] != ' ' && last_space > 0) {
            len = last_space; /* cut at the last space */
        }
        if (len == 0) len = 1;
        memcpy(info_lines[info_count], p, (size_t)len);
        info_lines[info_count][len] = '\0';
        info_count++;
        p += len;
    }
}

static void
info_add_flags(const char* label, unsigned bits, const char* const* names, int n, int width_px) {
    char text[200];
    size_t at = (size_t)snprintf(text, sizeof(text), "%s", label);
    int any = 0;
    for (int i = 0; i < n && at < sizeof(text); i++) {
        if (bits & (1u << i) && names[i][0]) {
            at += (size_t)snprintf(text + at, sizeof(text) - at, "%s%s", any ? ", " : "", names[i]);
            any = 1;
        }
    }
    if (any) {
        info_add_text(text, width_px);
    }
}

static void
info_build(const gd_item* cur, int width_px) {
    static const char* const genres[16] = {"Action",    "Racing",  "Simulation", "Sports",   "Light gun", "Fighting",
                                           "Shooter",   "Survival", "Adventure", "Platformer", "RPG",     "Shoot 'em up",
                                           "Strategy",  "Puzzle",  "Arcade",     "Music"};
    static const char* const extras[14] = {"Jump Pack", "Keyboard", "VGA",          "Mouse",  "Maracas",  "Wheel",
                                           "Microphone", "Arcade stick", "Light gun", "BBA",   "Fishing rod", "ASCII pad",
                                           "Dreameye",  "Modem"};
    static const char* const nets[4] = {"modem", "broadband adapter", "W5500 (patched)", "serial (patched)"};
    info_item = cur;
    info_count = 0;
    struct db_item* meta = NULL;
    if (!cur || !have_meta || db_get_meta(cur->product, &meta) || !meta) {
        info_add_text("No information for this game (META.DAT).", width_px);
        return;
    }
    info_add_flags("Genre: ", meta->genre, genres, 16, width_px);
    info_add_flags("Connects by: ", db_item_connections(meta), nets, 4, width_px);
    info_add_flags("Uses: ", db_item_accessories(meta), extras, 14, width_px);
    if (meta->description[0] && info_count < INFO_MAX_LINES) {
        char desc[sizeof(meta->description) + 1];
        memcpy(desc, meta->description, sizeof(meta->description));
        desc[sizeof(meta->description)] = '\0';
        info_lines[info_count++][0] = '\0'; /* a blank line before the description */
        info_add_text(desc, width_px);
    }
}

/* ---- The feature logos of the back of the case (players, Visual Memory, Vibration / Jump / puru puru Pack, ...), drawn in the style of
 * the game's region: PAL logo tiles, the American arrow tags, the Japanese white boxes. Pictures are in feature_badges.h (made by
 * tools/gen_badges.py; openMenu/FEATURE_LOGOS.md lists which are real logos, which a poor scan and which only placeholders). ---- */
static int fb_id[FB_REGIONS][FB_COUNT];
static unsigned char fb_made[FB_REGIONS][FB_COUNT];

static int
fb_pow2(int v) {
    int p = 8;
    while (p < v) {
        p <<= 1;
    }
    return p;
}

/* The picture of a badge (made on first use, padded to the power of two sizes the PVR needs); -1 when there is none. */
static int
fb_get(int region, int key, int* pw, int* ph) {
    const feature_badge* b = &feature_badges[region][key];
    if (!b->px || b->w <= 0 || b->w > 256 || b->h <= 0 || b->h > 64) {
        return -1;
    }
    *pw = fb_pow2(b->w);
    *ph = fb_pow2(b->h);
    if (!fb_made[region][key] || !gfx_dyn_valid(fb_id[region][key])) {
        static unsigned short buf[256 * 64];
        memset(buf, 0, (size_t)*pw * (size_t)*ph * 2u);
        for (int y = 0; y < b->h; y++) {
            memcpy(&buf[y * *pw], &b->px[y * b->w], (size_t)b->w * 2u);
        }
        fb_id[region][key] = gfx_dyn_create(buf, *pw, *ph);
        fb_made[region][key] = fb_id[region][key] >= 0;
    }
    return fb_made[region][key] ? fb_id[region][key] : -1;
}

static void
fb_free_all(void) {
    for (int r = 0; r < FB_REGIONS; r++) {
        for (int k = 0; k < FB_COUNT; k++) {
            if (fb_made[r][k]) {
                gfx_dyn_free(fb_id[r][k]);
                fb_made[r][k] = 0;
            }
        }
    }
}

/* The logos' keys of what the game supports, in the order of the case's back; the region's style in *region. */
static int
feature_keys(const gd_item* cur, const struct db_item* meta, int* keys, int* region_out) {
    int region = FB_REGION_JP;
    if (serial_is_pal(cur->product) || (strchr(cur->region, 'E') && !strchr(cur->region, 'U') && !strchr(cur->region, 'J'))) {
        region = FB_REGION_PAL;
    } else if (strchr(cur->region, 'U')) {
        region = FB_REGION_US;
    }
    if (region == FB_REGION_JP && (favorites_flags() & FORK_FLAG_JP_LOGOS_EN)) {
        region = FB_REGION_JPEN; /* the same logos with their text in English (Settings, Display, Japanese logos) */
    }
    int n = 0;
    const int np = meta->num_players;
    if (np > 0) {
        keys[n++] = np == 1 ? FB_P1 : np == 2 ? (region == FB_REGION_US ? FB_P2 : FB_P12) : np <= 4 ? FB_P14 : FB_P16;
    }
    const unsigned conn = db_item_connections(meta); /* modem, BBA, W5500, serial: none or any combination */
    if (conn) keys[n++] = FB_ONLINE;
    if (meta->vmu_blocks) keys[n++] = FB_VMU;
    const unsigned acc = db_item_accessories(meta); /* all sixteen flags (the high byte is new; 0 in older files) */
    if (acc & ACCESORIES_JUMP_PACK) keys[n++] = FB_VIB;
    if (acc & ACCESORIES_FISHING_ROD) keys[n++] = FB_FISHING;
    if (acc & ACCESORIES_ARCADE_STICK) keys[n++] = FB_STICK;
    if (acc & ACCESORIES_LIGHTGUN) keys[n++] = FB_GUN;
    if (acc & ACCESORIES_RACING_WHEEL) keys[n++] = FB_WHEEL;
    if (acc & ACCESORIES_KEYBOARD) keys[n++] = FB_KEYBOARD;
    if (acc & ACCESORIES_VGA) keys[n++] = FB_VGA;
    if (acc & ACCESORIES_MICROPHONE) keys[n++] = FB_MIC;
    if (acc & ACCESORIES_MOUSE) keys[n++] = FB_MOUSE;
    if (acc & ACCESORIES_MARACAS) keys[n++] = FB_MARACAS;
    if (acc & ACCESORIES_DREAMEYE) keys[n++] = FB_DREAMEYE;
    if ((acc & ACCESORIES_MODEM) || (conn & CONNECT_MODEM)) keys[n++] = FB_MODEM;
    if ((acc & ACCESORIES_BBA) || (conn & CONNECT_BBA)) keys[n++] = FB_BBA;
    if (conn & CONNECT_W5500) keys[n++] = FB_W5500;
    if (conn & CONNECT_SERIAL) keys[n++] = FB_SERIAL;
    if (region == FB_REGION_JP || region == FB_REGION_JPEN) keys[n++] = FB_DISC;

    *region_out = region;
    return n;
}

/* The number the menu writes into a badge (the Visual Memory blocks, the disc count), at the badge's top left (bx, by). */
static void
draw_badge_number(const gd_item* cur, const struct db_item* meta, int region, int key, float bx, float by, float s) {
    const feature_badge* b = &feature_badges[region][key];
    if (b->num_x < 0) {
        return;
    }
    char t[16] = "";
    if (key == FB_VMU) {
        if (region == FB_REGION_US) {
            snprintf(t, sizeof(t), "%d blocks", meta->vmu_blocks);
        } else {
            snprintf(t, sizeof(t), "%d", meta->vmu_blocks);
        }
    } else if (key == FB_DISC) {
        snprintf(t, sizeof(t), "%d", gd_item_disc_total(cur->disc) > 0 ? gd_item_disc_total(cur->disc) : 1);
    }
    gfx_text_scaled(t, bx + (float)b->num_x * s, by + (float)b->num_y * s, 0.5f, 0xFF000000u, 0.45f * s);
}

/* Draws the logos of what the game supports in rows from (x, y), as wide as `width`; returns the height used. */
static float
draw_features(const gd_item* cur, float x, float y, float width, float bottom) {
    static const gd_item* last;
    if (cur != last) { /* another game: the pictures of the last one are let go */
        fb_free_all();
        last = cur;
    }
    struct db_item* meta = NULL;
    if (!cur || !cur->product[0] || !have_meta || db_get_meta(cur->product, &meta) || !meta) {
        return 0.0f;
    }
    int region, keys[FB_COUNT];
    const int n = feature_keys(cur, meta, keys, &region);

    const float gap = 4.0f;
    float cx = 0.0f, cy = 0.0f, row_h = 0.0f;
    for (int i = 0; i < n; i++) {
        const feature_badge* b = &feature_badges[region][keys[i]];
        int pw, ph, id = fb_get(region, keys[i], &pw, &ph);
        if (id < 0) {
            continue;
        }
        if (cx > 0.0f && cx + (float)b->w > width) { /* next row */
            cy += row_h + gap;
            cx = row_h = 0.0f;
        }
        if (y + cy + (float)b->h > bottom) { /* no room left in the box */
            break;
        }
        gfx_image(id, x + cx, y + cy, (float)pw, (float)ph, PANE_Z + 0.00008f);
        draw_badge_number(cur, meta, region, keys[i], x + cx, y + cy, 1.0f);
        cx += (float)b->w + gap;
        row_h = row_h > (float)b->h ? row_h : (float)b->h;
    }
    return n ? cy + row_h + gap : 0.0f;
}

/* The strip under the card in the list: the game's features as small icons in a row (the device drawings of the PAL logos; the others as small
 * labelled tags), in the title strip's look. They shrink together when they do not all fit. */
static int fi_id[FB_COUNT];
static unsigned char fi_made[FB_COUNT];

static int
fi_get(int key, int* pw, int* ph) {
    const feature_icon* ic = &feature_icons[key];
    if (!ic->px || ic->w <= 0 || ic->w > 64 || ic->h <= 0 || ic->h > 64) {
        return -1;
    }
    *pw = fb_pow2(ic->w);
    *ph = fb_pow2(ic->h);
    if (!fi_made[key] || !gfx_dyn_valid(fi_id[key])) {
        static unsigned short buf[64 * 64];
        memset(buf, 0, (size_t)*pw * (size_t)*ph * 2u);
        for (int y = 0; y < ic->h; y++) {
            memcpy(&buf[y * *pw], &ic->px[y * ic->w], (size_t)ic->w * 2u);
        }
        fi_id[key] = gfx_dyn_create(buf, *pw, *ph);
        fi_made[key] = fi_id[key] >= 0;
    }
    return fi_made[key] ? fi_id[key] : -1;
}

/* All the small icons, made once at start-up and kept (about 20 pictures of at most 64 x 64): a new game in the list only draws
 * them (making a game's icons again cost one to three milliseconds each time the cursor moved on) */
static void
fi_prewarm(void) {
    for (int k = 0; k < FB_COUNT; k++) {
        int pw, ph;
        if (feature_icons[k].px) {
            fi_get(k, &pw, &ph);
        }
    }
}

static const char*
fi_label(int key) {
    switch (key) {
        case FB_P1: return "1P";
        case FB_P2: return "2P";
        case FB_P12: return "1-2P";
        case FB_P14: return "1-4P";
        case FB_P16: return "1-6P";
        case FB_ONLINE: return "NET";
        case FB_FISHING: return "FSH";
        case FB_MIC: return "MIC";
        case FB_MOUSE: return "MSE";
        case FB_MARACAS: return "MRC";
        case FB_DREAMEYE: return "EYE";
        case FB_MODEM: return "MDM";
        case FB_BBA: return "BBA";
        case FB_W5500: return "W5500";
        case FB_SERIAL: return "SER";
        case FB_DISC: return "DISC";
        default: return "?";
    }
}

/* Draws the strip at (x, y), `w` wide: the icons at the logos' own size in a row, a second row when they do not fit (the strip grows to it);
 * returns its height (0 when the game has nothing to show). The icons shrink only if even two rows are not enough. */
static float
draw_feature_strip(const gd_item* cur, float x, float y, float w, int full) {
    struct db_item* meta = NULL;
    if (!cur || uil_is_folder(cur) || !cur->product[0] || !have_meta || db_get_meta(cur->product, &meta) || !meta) {
        return 0.0f;
    }
    int region, keys[FB_COUNT];
    const int n = feature_keys(cur, meta, keys, &region);
    if (n <= 0) {
        return 0.0f;
    }
    const float pad = 8.0f, vpad = 3.0f, gap = 6.0f, row_h = 34.0f, tag_h = 20.0f, text_s = 0.55f, avail = w - 2.0f * pad;
    float iw[FB_COUNT], s = 1.0f;
    int rows = 1, row_of[FB_COUNT];
    for (int i = 0; i < n; i++) {
        const feature_icon* ic = &feature_icons[keys[i]];
        iw[i] = full && feature_badges[region][keys[i]].px ? (float)feature_badges[region][keys[i]].w
                : ic->px ? (float)ic->w : (float)gfx_text_width(fi_label(keys[i])) * text_s + 10.0f;
    }
    for (;; s -= 0.05f) { /* flow the icons into rows; two rows at most */
        float cx = 0.0f;
        rows = 1;
        for (int i = 0; i < n; i++) {
            const float ww = iw[i] * s;
            if (cx > 0.0f && cx + ww > avail) {
                rows++;
                cx = 0.0f;
            }
            row_of[i] = rows - 1;
            cx += ww + gap * s;
        }
        if (rows <= 2 || s <= 0.6f) {
            break;
        }
    }
    const float h = 2.0f * vpad + (float)rows * row_h * s + (float)(rows - 1) * 2.0f;
    draw_strip_bg(x, y, w, h);
    float cx = 0.0f;
    int row = 0;
    for (int i = 0; i < n; i++) {
        const feature_icon* ic = &feature_icons[keys[i]];
        const float ww = iw[i] * s;
        if (row_of[i] != row) {
            row = row_of[i];
            cx = 0.0f;
        }
        if (row >= 2) {
            break; /* no room: the rest is left out */
        }
        const float ry = y + vpad + (float)row * (row_h * s + 2.0f);
        int pw, ph, id = -1;
        if (full && feature_badges[region][keys[i]].px) { /* the whole logo, as on the case's back (shared with the information box's pictures) */
            const feature_badge* fb = &feature_badges[region][keys[i]];
            id = fb_get(region, keys[i], &pw, &ph);
            if (id >= 0) {
                const float bh = (float)fb->h * s;
                const float bx = x + pad + cx, by = ry + (row_h * s - bh) / 2.0f;
                gfx_image(id, bx, by, (float)pw * s, (float)ph * s, PANE_Z + 0.00012f);
                draw_badge_number(cur, meta, region, keys[i], bx, by, s);
                cx += ww + gap * s;
                continue;
            }
        }
        id = ic->px ? fi_get(keys[i], &pw, &ph) : -1;
        if (id >= 0) {
            const float ih = (float)ic->h * s;
            gfx_image(id, x + pad + cx, ry + (row_h * s - ih) / 2.0f, (float)pw * s, (float)ph * s, PANE_Z + 0.00012f);
        } else {
            const float th = tag_h * s, ty = ry + (row_h * s - th) / 2.0f;
            const int blue = keys[i] <= FB_ONLINE;
            gfx_rrect(x + pad + cx, ty, ww, th, 5.0f * s, PANE_Z + 0.00012f, blue ? 0xFF2E6FB0u : 0xFF727C9Cu);
            gfx_text_scaled(fi_label(keys[i]), x + pad + cx + 5.0f * s, ty + th / 2.0f - 12.0f * text_s * s, 0.5f, 0xFFFFFFFFu, text_s * s);
        }
        cx += ww + gap * s;
    }
    return h;
}

static void
draw_viewer(void) {
    char lines[3][20];
    float top, bottom;
    blist_rows_extent_px(&glist, &top, &bottom);
    gfx_pane(VIEW_PANE_X, top, VIEW_PANE_W, bottom - top, PANE_Z, BSCENE_PANE_ARGB);
    const gd_item* cur = uil_item(uil_cursor());
    if (cur) {
        float y = top + 10.0f;
        int n = wrap_text(cur->name, 15, lines, 3);
        for (int i = 0; i < n; i++) {
            gfx_text(lines[i], VIEW_PANE_X + 10.0f, y, 0.5f, 0xFFFFFFFFu, 1);
            y += GFX_LINE_H - 4.0f;
        }
        char info[2][24];
        int k = game_info_lines(cur, info);
        y += 4.0f;
        for (int i = 0; i < k; i++) {
            gfx_text(info[i], VIEW_PANE_X + 10.0f, y, 0.5f, 0xFFC0C0C0u, 1);
            y += GFX_LINE_H - 4.0f;
        }
        y += 2.0f;
        y += draw_features(cur, VIEW_PANE_X + 10.0f, y, VIEW_PANE_W - 20.0f, bottom - 8.0f);
        /* the scrolling information (Up/Down) */
        if (cur != info_item) {
            info_build(cur, (int)VIEW_PANE_W - 24);
            viewer_scroll = 0;
        }
        y += 6.0f;
        if (y > bottom - 10.0f - INFO_LINE_H) { /* the logos filled the box: one line of the text is kept at its foot */
            y = bottom - 10.0f - INFO_LINE_H;
        }
        int visible = (int)((bottom - 10.0f - y) / INFO_LINE_H);
        visible = visible < 1 ? 1 : visible;
        viewer_lines_max = info_count > visible ? info_count - visible : 0;
        if (viewer_scroll > viewer_lines_max) viewer_scroll = viewer_lines_max;
        for (int i = 0; i < visible && viewer_scroll + i < info_count; i++) {
            gfx_text_scaled(info_lines[viewer_scroll + i], VIEW_PANE_X + 10.0f, y + (float)i * INFO_LINE_H, 0.5f, 0xFFE0E0E0u,
                            INFO_SCALE);
        }
        if (viewer_scroll > 0) {
            gfx_text_scaled("^", VIEW_PANE_X + VIEW_PANE_W - 18.0f, y, 0.5f, 0xFFFFFFFFu, INFO_SCALE);
        }
        if (viewer_scroll < viewer_lines_max) {
            gfx_text_scaled("v", VIEW_PANE_X + VIEW_PANE_W - 18.0f, y + (float)(visible - 1) * INFO_LINE_H, 0.5f, 0xFFFFFFFFu,
                            INFO_SCALE);
        }
    }
    draw_feature_strip(cur, 140.0f, 372.0f, 460.0f, 1);
    float rot[3] = {viewer_rot[0], viewer_rot[1], 0.0f};
    bcase_draw_posed(&gcase, &menu.scene, VIEW_CX, (top + bottom) / 2.0f, VIEW_SIZE * viewer_zoom, rot, case_bind, NULL,
                     near_sink(gfx_sink()));
    /* the BACK marker of the list, selected: lit, its frame blinking */
    const bvm_obj* back = bvm_find(&menu.vm, 0x1110);
    if (back) {
        bmenu_back_style(&menu, 1, glist.anim, glist.pal_console);
        menu.scene.parts = BSCENE_PART_ALL;
        bscene_draw_object(&menu.scene, back, gfx_sink());
        menu.scene.ovr_n = 0;
    }
}

static void launch_selected(void);
static void open_options(void);

static void
open_viewer(void) {
    glist.back_selected = 0;
    viewer_open = 1;
    viewer_reset();
    sound_sfx(BAUDIO_SFX_ENTER);
}

static void
close_viewer(void) {
    viewer_open = 0;
    dragging = 0;
    sound_sfx(BAUDIO_SFX_CANCEL);
}

static void
handle_viewer(button_t b) {
    switch (b) {
        case BTN_B: close_viewer(); break;
        case BTN_A:
            if (pointer.clicked) { /* a click only leaves when it is on BACK (elsewhere it starts a drag) */
                if (blist_back_at_px_l(&glist, pointer_screen_x(), (float)pointer.y)) {
                    close_viewer();
                }
            } else {
                launch_selected(); /* only returns if the game could not be started */
            }
            break;
        case BTN_Y:
            viewer_flip();
            sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_X: open_options(); break;
        case BTN_LEFT: viewer_target[1] -= VIEW_DPAD_STEP; break; /* eased there, as a held stick would */
        case BTN_RIGHT: viewer_target[1] += VIEW_DPAD_STEP; break;
        case BTN_UP:
        case BTN_PAGE_UP:
            if (viewer_scroll > 0) {
                viewer_scroll -= b == BTN_UP ? 1 : 4;
                viewer_scroll = viewer_scroll < 0 ? 0 : viewer_scroll;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_DOWN:
        case BTN_PAGE_DOWN:
            if (viewer_scroll < viewer_lines_max) {
                viewer_scroll += b == BTN_DOWN ? 1 : 4;
                viewer_scroll = viewer_scroll > viewer_lines_max ? viewer_lines_max : viewer_scroll;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        default: break;
    }
}

#define POPUP_X 120.0f /* centred on the screen */
#define POPUP_W 400.0f
#define POPUP_ROWS 8

/* The window panels take the colour of their screen, as in the BIOS (the colour of the main menu
 * item the screen belongs to): orange Play, green File, blue Music / online, magenta Settings. */
static uint32_t
screen_accent(void) {
    switch (screen) {
        case SCREEN_GAMES: return BMENU_ACCENT_PLAY;
        case SCREEN_FILE:
        case SCREEN_CTRL: return BMENU_ACCENT_FILE;
        case SCREEN_MUSIC:
        case SCREEN_INTERNET:
        case SCREEN_RADIO: return BMENU_ACCENT_MUSIC;
        case SCREEN_SETTINGS:
        case SCREEN_DATETIME: return BMENU_ACCENT_SETTINGS;
        default: return BMENU_ACCENT_MAIN;
    }
}

typedef const char* (*popup_name_fn)(int index);
typedef int (*popup_dim_fn)(int index); /* nonzero: the row is shown greyed (not available yet) */

/* y of the first row of a popup with `rows` rows: the popup panel is centred on the screen. */
static float
popup_rows_y(int rows) {
    float panel_h = (float)(rows + 2) * GFX_LINE_H + 16.0f + 20.0f;
    return 240.0f - panel_h / 2.0f + 50.0f;
}

/* A BIOS-style popup list: title, a few rows with the selected one highlighted, its buttons at the bottom. */
static void
draw_popup(const char* title, const char* hint, int count, int sel, popup_name_fn name, popup_dim_fn dim) {
    char line[64];
    int first = sel >= POPUP_ROWS ? sel - POPUP_ROWS + 1 : 0;
    int rows = count < POPUP_ROWS ? count : POPUP_ROWS;
    float h = (float)(rows + 2) * GFX_LINE_H + 16.0f;
    const float rows_y = popup_rows_y(rows);
    gfx_set_on_top(GFX_TOP_POPUP); /* over the screen's 3D objects (memory cards, covers) whatever their depth */
    bscene_draw_panel(&menu.scene, POPUP_X - 10.0f, rows_y - 50.0f, POPUP_W + 20.0f, h + 20.0f, screen_accent(), gfx_sink());
    gfx_text(title, POPUP_X + 16.0f, rows_y - 32.0f, 0.7f, 0xFFFFFFFFu, 1);
    for (int i = 0; i < rows; i++) {
        float y = rows_y + (float)i * GFX_LINE_H;
        int is_sel = first + i == sel;
        if (is_sel) {
            gfx_rect(POPUP_X + 8.0f, y, POPUP_W - 16.0f, (float)GFX_LINE_H, 0.65f, 0x60FFFFFFu);
        }
        snprintf(line, sizeof(line), "%.38s", name(first + i));
        uint32_t col = dim && dim(first + i) ? 0xFF707070u : (is_sel ? 0xFFFFFFFFu : 0xFFC0C0C0u);
        gfx_text(line, POPUP_X + 16.0f, y, 0.7f, col, is_sel);
    }
    ub_line(hint, POPUP_X + 16.0f, rows_y + (float)rows * GFX_LINE_H + 2.0f, 0.7f, 0xFFA0A0A0u);
    gfx_set_on_top(GFX_TOP_NONE);
}

/* ---- A window of text lines with choices among them (Serial VMU, warnings, Exit to BIOS, Save/Load): BIOS panel, as wide and as tall as
 * its lines. A line is plain text (row -1) or belongs to a choice; "" is a gap. ---- */
#define WINDOW_LINE_H 24.0f
#define WINDOW_GAP_H 10.0f
#define WINDOW_HEAD_H 32.0f
#define WINDOW_PAD 18.0f
#define WINDOW_LARGE 12 /* lines from which the text behind the window is left out */

typedef const char* (*window_line_fn)(int index, int* row);

typedef struct {
    float x, y, w, h; /* the inside: title, then the lines */
} window_box;

static window_box
window_measure(const char* title, int lines, window_line_fn line) {
    window_box b;
    float w = (float)gfx_text_width(title);
    b.h = WINDOW_HEAD_H;
    for (int i = 0, row; i < lines; i++) {
        const char* t = line(i, &row);
        float lw = (float)gfx_text_width(t);
        w = lw > w ? lw : w;
        b.h += t[0] ? WINDOW_LINE_H : WINDOW_GAP_H;
    }
    b.w = w < 260.0f ? 260.0f : w;
    b.x = 320.0f - b.w / 2.0f;
    b.y = 240.0f - b.h / 2.0f;
    return b;
}

static void
draw_window(const char* title, int lines, window_line_fn line, int sel) {
    window_box b = window_measure(title, lines, line);
    float y = b.y + WINDOW_HEAD_H;
    gfx_set_on_top(GFX_TOP_POPUP);
    bscene_draw_panel(&menu.scene, b.x - WINDOW_PAD, b.y - WINDOW_PAD, b.w + 2.0f * WINDOW_PAD, b.h + 2.0f * WINDOW_PAD, screen_accent(),
                      gfx_sink());
    gfx_text(title, b.x, b.y, 0.7f, 0xFFFFFFFFu, 1);
    for (int i = 0, row; i < lines; i++) {
        const char* t = line(i, &row);
        if (!t[0]) {
            y += WINDOW_GAP_H;
            continue;
        }
        int on = row >= 0 && row == sel;
        if (on) {
            gfx_rect(b.x - 8.0f, y - 1.0f, b.w + 16.0f, WINDOW_LINE_H, 0.65f, 0x60FFFFFFu);
        }
        gfx_text(t, b.x, y, 0.7f, on ? 0xFFFFFFFFu : (row >= 0 ? 0xFFC0C0C0u : 0xFFE0E0E0u), on);
        y += WINDOW_LINE_H;
    }
    gfx_set_on_top(GFX_TOP_NONE);
}

/* The choice under a point, -1 for none. */
static int
window_row_at(const char* title, int lines, window_line_fn line, float px, float py) {
    window_box b = window_measure(title, lines, line);
    float y = b.y + WINDOW_HEAD_H;
    if (px < b.x - 8.0f || px > b.x + b.w + 8.0f) {
        return -1;
    }
    for (int i = 0, row; i < lines; i++) {
        float h = line(i, &row)[0] ? WINDOW_LINE_H : WINDOW_GAP_H;
        if (py >= y && py < y + h) {
            return row;
        }
        y += h;
    }
    return -1;
}

static int
popup_count(void) {
    return popup_favorites ? favorites_count() : history_recent_count();
}

static const gd_item*
popup_item(int index) {
    return popup_favorites ? favorites_item(index) : history_recent(index);
}

static const char*
recent_name(int index) {
    const gd_item* g = popup_item(index);
    return g ? g->name : "?";
}

/* ---- The VMU menu of the File screen (X on a memory card of the grid): what can be chosen for that card. The wording follows the Serial VMU
 * row of Settings: Off, or On with the port and socket. ---- */
static int vmu_menu_open;
static int vmu_menu_slot;
static int vmu_menu_row;
#define VMU_MENU_ROWS 3
static int browse_open; /* the Serial VMU save browser, opened from the VMU menu */
static int browse_row;

static void
vmu_slot_name(int slot, char out[3]) {
    out[0] = (char)('A' + slot / 2);
    out[1] = (char)('1' + slot % 2);
    out[2] = '\0';
}

static const char*
vmu_menu_name(int index) {
    return index == 0 ? "Set as Serial VMU" : (index == 1 ? "Serial VMU Off" : "Load a Serial VMU save");
}

static int
vmu_menu_dim(int index) {
    int on = svmu_slot();
    if (index == 2) {
        return !savefile_sd_available(); /* the saves are on the serial SD card */
    }
    if (index == 0 && !savefile_sd_available()) {
        return 1; /* as the Settings row, which only shows with the SD card */
    }
    return index == 0 ? on == vmu_menu_slot : on < 0; /* already so */
}

static void
draw_vmu_menu(void) {
    char slot[3], title[32];
    vmu_slot_name(vmu_menu_slot, slot);
    snprintf(title, sizeof(title), "VMU %s%s", slot, svmu_slot() == vmu_menu_slot ? "  (Serial VMU)" : "");
    draw_popup(title, "A: select   B: back", VMU_MENU_ROWS, vmu_menu_row, vmu_menu_name, vmu_menu_dim);
}

static void
draw_browse(void) {
    char title[40], hint[40], slot[3];
    int n = svmu_browse_count();
    vmu_slot_name(vmu_menu_slot, slot);
    if (n < 0) {
        draw_popup("Serial VMU saves", "Reading the SD card...", 0, 0, svmu_browse_name, NULL);
    } else if (n == 0) {
        draw_popup("Serial VMU saves", "None on the SD card   B: back", 0, 0, svmu_browse_name, NULL);
    } else {
        snprintf(title, sizeof(title), "Serial VMU saves  %d/%d", browse_row + 1, n);
        snprintf(hint, sizeof(hint), "A: copy to %s   B: back", slot);
        draw_popup(title, hint, n, browse_row, svmu_browse_name, NULL);
    }
}

static void
close_browse(void) {
    browse_open = 0;
    svmu_browse_close();
}

static void
handle_browse(button_t b) {
    int n = svmu_browse_count();
    int row = browse_row;
    switch (b) {
        case BTN_UP: row = n > 0 ? (row + n - 1) % n : 0; break;
        case BTN_DOWN: row = n > 0 ? (row + 1) % n : 0; break;
        case BTN_PAGE_UP: row = row - POPUP_ROWS < 0 ? 0 : row - POPUP_ROWS; break;
        case BTN_PAGE_DOWN: row = n > 0 ? (row + POPUP_ROWS > n - 1 ? n - 1 : row + POPUP_ROWS) : 0; break;
        case BTN_A:
            if (n <= 0) {
                sound_sfx(BAUDIO_SFX_ERROR);
                break;
            }
            sound_sfx(BAUDIO_SFX_CONFIRM);
            svmu_begin_load(browse_row, vmu_menu_slot); /* the Serial VMU popup asks and copies */
            close_browse();
            break;
        case BTN_B:
        case BTN_X:
            sound_sfx(BAUDIO_SFX_CANCEL);
            close_browse();
            vmu_menu_open = 1; /* back to the card's menu */
            break;
        default: break;
    }
    if (row != browse_row && n > 0) {
        browse_row = row;
        sound_sfx(BAUDIO_SFX_CURSOR);
    }
}

static void
handle_vmu_menu(button_t b) {
    switch (b) {
        case BTN_UP:
        case BTN_DOWN: {
            int row = b == BTN_UP ? (vmu_menu_row > 0 ? vmu_menu_row - 1 : 0)
                                  : (vmu_menu_row < VMU_MENU_ROWS - 1 ? vmu_menu_row + 1 : VMU_MENU_ROWS - 1);
            if (row != vmu_menu_row) {
                vmu_menu_row = row;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        }
        case BTN_A: {
            char slot[3], text[32];
            if (vmu_menu_dim(vmu_menu_row)) {
                sound_sfx(BAUDIO_SFX_ERROR);
                break;
            }
            if (vmu_menu_row == 2) {
                if (svmu_browse_start() != 0) {
                    sound_sfx(BAUDIO_SFX_ERROR);
                    show_notice("Serial SD card not found");
                    break;
                }
                sound_sfx(BAUDIO_SFX_ENTER);
                vmu_menu_open = 0;
                browse_open = 1;
                browse_row = 0;
                break;
            }
            if (vmu_menu_row == 0) {
                uis_set_serial_vmu(SERIAL_VMU_A1 + vmu_menu_slot);
                vmu_slot_name(vmu_menu_slot, slot);
                snprintf(text, sizeof(text), "Serial VMU: On (%s)", slot);
            } else {
                uis_set_serial_vmu(SERIAL_VMU_OFF);
                snprintf(text, sizeof(text), "Serial VMU: Off");
            }
            if (uis_commit() != 0) {
                sound_sfx(BAUDIO_SFX_ERROR);
                show_notice("Could not save settings");
            } else {
                sound_sfx(BAUDIO_SFX_CONFIRM);
                show_notice(text);
            }
            vmu_menu_open = 0;
            break;
        }
        case BTN_B:
        case BTN_X:
            sound_sfx(BAUDIO_SFX_CANCEL);
            vmu_menu_open = 0;
            break;
        default: break;
    }
}

/* ---- Settings page ---------------------------------------------------------------------- */

/* The icon of a tab. */
static void
page_row(void* user, int index, bpage_row* out) {
    (void)user;
    out->icon = uis_group_icon(index);
}

/* Text of the visible rows, then the objects themselves. */
static void
settings_sync(void) {
    char line[BPAGE_LABEL_MAX];
    page.editing = uis_editing() && !quick_open;
    for (int s = 0; s < BPAGE_SLOTS; s++) {
        int row = bpage_row_in_slot(&page, s);
        if (row >= 0) {
            snprintf(line, sizeof(line), "%.20s\t%.20s", uis_label(row), uis_value(row));
        } else {
            line[0] = '\0';
        }
        gfx_set_label((uint16_t)BPAGE_TEXT_ID(s), line);
    }
    bpage_sync(&page, page_row, NULL);
}

static void
draw_about(void) {
    char line[48];
    gfx_set_on_top(GFX_TOP_POPUP); /* the closing gfx_set_on_top(0) is at the end */
    bscene_draw_panel(&menu.scene, 110.0f, 90.0f, 420.0f, 270.0f, screen_accent(), gfx_sink());
    gfx_text("About", 144.0f, 108.0f, 0.7f, 0xFFFFFFFFu, 1);
#ifdef OPENMENU_BUILD_VERSION
    snprintf(line, sizeof(line), "openMenu  %.24s", OPENMENU_BUILD_VERSION);
#else
    snprintf(line, sizeof(line), "openMenu");
#endif
    gfx_text(line, 144.0f, 148.0f, 0.7f, 0xFFFFFFFFu, 0);
    snprintf(line, sizeof(line), "BIOS %.30s", g_rom ? g_rom->revision : "?");
    gfx_text(line, 144.0f, 180.0f, 0.7f, 0xFFC0C0C0u, 0);
    gfx_text(sound_status(), 144.0f, 212.0f, 0.7f, 0xFFC0C0C0u, 0);
    gfx_text("A 3D menu made from the", 144.0f, 252.0f, 0.7f, 0xFFA0A0A0u, 0);
    gfx_text("Dreamcast BIOS menu.", 144.0f, 280.0f, 0.7f, 0xFFA0A0A0u, 0);
    ub_line("A: Close", 144.0f, 316.0f, 0.7f, 0xFFA0A0A0u);
    gfx_set_on_top(GFX_TOP_NONE);
}

/* ---- Credits (Settings > Other > Credits): who this menu is built on, Derek Pascarella (ateam) first. Up / Down scroll. ---- */
static const struct {
    char head; /* a name (white) or what they did (grey) */
    const char* text;
} credits_lines[] = {
    {1, "Derek Pascarella (ateam)"},
    {0, "openMenu Virtual Folder Bundle,"},
    {0, "which this menu is a fork of:"},
    {0, "virtual folders, the Card"},
    {0, "Manager, Dreamcast Now!,"},
    {0, "Serial VMU, multi-disc games,"},
    {0, "recently played and much more"},
    {1, "mrneo240 (Hayden Kowalchuk)"},
    {0, "the original openMenu"},
    {1, "megavolt85"},
    {0, "new features"},
    {1, "sbstnc"},
    {0, "the Docker development setup"},
    {1, "Sonik"},
    {0, "GD MENU Card Manager"},
    {1, "darc"},
    {0, "Redump2CDI"},
    {1, "The Dreamcast scene"},
    {0, "GDEMU, KallistiOS, VM2,"},
    {0, "VMU Pro, USB4Maple, Pico2Maple,"},
    {0, "DreamPi, Dreamcast Now!, DCNET,"},
    {0, "Bleem!, Bloom, and everyone"},
    {0, "who documented the BIOS"},
    {1, "enfilade, dcplaya"},
    {0, "radio stations, visualizers"},
    {1, "lieff"},
    {0, "minimp3, the radio's decoder"},
    {1, "Testers of the original"},
    {0, "NO HXRO, SEGA RPG FAN, Kanji,"},
    {0, "agarpac, null, Ade, NeoGohan,"},
    {0, "pipporamone, Tongara,"},
    {0, "Chris Daioglou,"},
    {0, "Retro Repair Corner, Farkus,"},
    {0, "FMRad10, Colin L.,"},
    {0, "PlayerGameSK, Virtua Shenmue,"},
    {0, "Nachosonic, Patrick Graham,"},
    {0, "onlycodered, Hass, RazorX"},
    {1, "This version: blaskkaffe"},
};
#define CREDITS_N ((int)(sizeof(credits_lines) / sizeof(credits_lines[0])))
#define CREDITS_ROWS 8
#define CREDITS_X 90.0f
#define CREDITS_W 460.0f
#define CREDITS_Y 92.0f /* the title's line */

static void
draw_credits(void) {
    const float h = (float)(CREDITS_ROWS + 2) * GFX_LINE_H + 16.0f;
    bscene_draw_panel(&menu.scene, CREDITS_X - 10.0f, CREDITS_Y - 18.0f, CREDITS_W + 20.0f, h + 20.0f, screen_accent(), gfx_sink());
    gfx_text("Credits", CREDITS_X + 16.0f, CREDITS_Y, 0.7f, 0xFFFFFFFFu, 1);
    const float rows_y = CREDITS_Y + (float)GFX_LINE_H + 6.0f;
    for (int i = 0; i < CREDITS_ROWS && credits_top + i < CREDITS_N; i++) {
        const int k = credits_top + i;
        const int head = credits_lines[k].head;
        gfx_text(credits_lines[k].text, CREDITS_X + (head ? 16.0f : 32.0f), rows_y + (float)i * GFX_LINE_H, 0.7f,
                 head ? 0xFFFFFFFFu : 0xFFB0B0B0u, head);
    }
    /* the scroll bar on the right */
    const float bar_h = (float)CREDITS_ROWS * GFX_LINE_H;
    const float th = bar_h * (float)CREDITS_ROWS / (float)CREDITS_N;
    const float ty = rows_y + (bar_h - th) * (float)credits_top / (float)(CREDITS_N - CREDITS_ROWS);
    gfx_rect(CREDITS_X + CREDITS_W - 12.0f, rows_y, 4.0f, bar_h, 0.66f, 0x40FFFFFFu);
    gfx_rect(CREDITS_X + CREDITS_W - 12.0f, ty, 4.0f, th, 0.67f, 0xC0FFFFFFu);
    ub_line("Up/Down: Scroll  B: Back", CREDITS_X + 16.0f, rows_y + (float)CREDITS_ROWS * GFX_LINE_H + 2.0f, 0.7f, 0xFFA0A0A0u);
}

/* Draw `text` in the menu font at its own size, in at most `max_w` pixels: a longer text is cut and ends in "..". */
static void
text_fitted(const char* text, float x, float y, uint32_t color, float max_w) {
    char cut[100], tmp[100];
    snprintf(cut, sizeof(cut), "%s", text);
    if ((float)gfx_text_width(cut) > max_w) {
        size_t n = strlen(cut);
        while (n > 0) {
            cut[--n] = '\0';
            snprintf(tmp, sizeof(tmp), "%s..", cut);
            if ((float)gfx_text_width(tmp) <= max_w) {
                snprintf(cut, sizeof(cut), "%s", tmp);
                break;
            }
        }
    }
    gfx_text(cut, x, y, 0.5f, color, 1);
}

#define INFO_PITCH 25.0f /* three lines fit the information box */

/* `text` on one or two lines of at most `width` pixels, broken at a space; what is too long even so is cut with "..". */
static void
text_two_lines(const char* text, float x, float y, float width) {
    char first[96];
    snprintf(first, sizeof(first), "%s", text);
    const char* rest = "";
    if ((float)gfx_text_width(first) > width) {
        size_t n = strlen(first), cut = 0;
        for (size_t i = 1; i < n; i++) { /* the last space that still leaves the first line inside the width */
            char keep = first[i];
            first[i] = '\0';
            int fits = (float)gfx_text_width(first) <= width;
            first[i] = keep;
            if (!fits) {
                break;
            }
            if (first[i] == ' ') {
                cut = i;
            }
        }
        if (cut == 0) {
            cut = n; /* no space to break at: the whole text on one line, cut below */
        }
        rest = text + cut + (cut < n ? 1 : 0);
        first[cut] = '\0';
    }
    text_fitted(first, x, y, 0xFFFFFFFFu, width);
    if (*rest) {
        text_fitted(rest, x, y + INFO_PITCH, 0xFFFFFFFFu, width);
    }
}

/* The information under the box, its top: the group's or the row's help, and on the last line what
 * the buttons do. */
static void
draw_settings_info(void) {
    float x0, y0, x1, y1;
    const char* keys;
    bpage_info_rect_px(&x0, &y0, &x1, &y1);
    y0 -= 5.0f;
    if (page.on_tabs) {
        gfx_text(uis_group_name(page.tab), x0, y0, 0.5f, 0xFFFFFFFFu, 1);
        text_fitted(uis_group_help(page.tab), x0, y0 + INFO_PITCH, 0xFFD0D0D0u, x1 - x0);
        keys = "A: Open  X: Quick settings  B: Back";
    } else {
        text_two_lines(uis_help(page.cursor), x0, y0, x1 - x0);
        keys = page.editing                          ? "Up/Down: Choose  A: Keep  B: Undo"
               : uis_choice_count(page.cursor) < 2   ? "A: Open  X: Quick  B: Back"
               : uis_starred(page.cursor)            ? "A: Change  Y: Unstar  X: Quick"
                                                     : "A: Change  Y: Star  X: Quick  B: Back";
    }
    ub_line(keys, x0, y0 + 2.0f * INFO_PITCH + 3.0f, 0.5f, 0xFFD0D0D0u);
}

/* A five-pointed star. */
static void
draw_star(float cx, float cy, float r, float z, uint32_t argb) {
    static const float at[11][2] = {{0.0f, -1.0f}, {0.235f, -0.324f}, {0.951f, -0.309f}, {0.380f, 0.124f}, {0.588f, 0.809f}, {0.0f, 0.4f},
                                    {-0.588f, 0.809f}, {-0.380f, 0.124f}, {-0.951f, -0.309f}, {-0.235f, -0.324f}, {0.0f, -1.0f}};
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    for (int i = 0; i < 10; i++) {
        bscene_vtx v[3];
        memset(v, 0, sizeof(v));
        for (int k = 0; k < 3; k++) {
            v[k].x = cx + (k ? at[i + k - 1][0] * r : 0.0f);
            v[k].y = cy + (k ? at[i + k - 1][1] * r : 0.0f);
            v[k].invw = z;
            v[k].argb = argb;
        }
        gfx_sink()->strip(gfx_sink()->user, v, 3, none);
    }
}

#define STAR_COLOUR 0xFFF0D040u

static void
draw_settings(void) {
    if (credits_open) { /* a page of its own: the rows and their help would show through its panel */
        draw_credits();
        return;
    }
    bpage_draw(&page, gfx_sink()); /* the green arrows for more rows above / below are part of it */
    {
        float tx, ty, tw, th; /* the scroll bar between the arrows */
        if (bpage_scroll_thumb_px(&page, &tx, &ty, &tw, &th)) {
            gfx_rect(tx, ty, tw, th, 0.5f, BPAGE_THUMB_ARGB);
        }
    }
    for (int s = 0; s < BPAGE_SLOTS; s++) { /* the starred rows: a star at the end of the value */
        const int row = bpage_row_in_slot(&page, s);
        if (row >= 0 && uis_starred(row) && !(page.editing && row == page.cursor)) {
            draw_star(598.0f, bpage_slot_y_px(s), 9.0f, 0.5f, STAR_COLOUR);
        }
    }
    draw_settings_info();
    if (about_open) {
        draw_about();
    }
}

/* ---- Quick settings: X on the main menu or in Settings brings the starred rows down from the top of the screen, like the Internet sheet
 * but only as tall as they need. Left / Right change a value, Y takes a row out, X or B close it. ---- */
#define QUICK_FRAMES 16
#define QUICK_X 60.0f
#define QUICK_W 520.0f
#define QUICK_VALUE_X 330.0f
#define QUICK_TOP 66.0f /* the first row */
static int quick_rows[NP_QUICK]; /* as UIS_KEY numbers */
static int quick_n;
static int quick_sel;
static int quick_t; /* frames down */

static float
quick_height(void) {
    return QUICK_TOP + (float)(quick_n ? quick_n : 2) * (GFX_LINE_H + 4.0f) + 52.0f;
}

static void
draw_quick(void) {
    gfx_text("Quick settings", QUICK_X + 16.0f, 34.0f, 0.7f, 0xFFFFFFFFu, 1);
    for (int i = 0; i < quick_n; i++) {
        const float y = QUICK_TOP + (float)i * (GFX_LINE_H + 4.0f);
        const int on = i == quick_sel;
        gfx_rect(QUICK_VALUE_X - 10.0f, y, QUICK_X + QUICK_W - QUICK_VALUE_X, (float)GFX_LINE_H, 0.65f, on ? 0xFFC87840u : 0xFF7A4A86u);
        gfx_text(uis_label(quick_rows[i]), QUICK_X + 16.0f, y + 1.0f, 0.7f, on ? 0xFFFFFFFFu : 0xFFD0D0D0u, 1);
        gfx_text(uis_value(quick_rows[i]), QUICK_VALUE_X, y + 1.0f, 0.7f, 0xFFFFFFFFu, 1);
    }
    if (!quick_n) {
        gfx_text("Nothing here yet. Press Y on a", QUICK_X + 16.0f, QUICK_TOP, 0.7f, 0xFFD0D0D0u, 1);
        gfx_text("row in Settings to star it.", QUICK_X + 16.0f, QUICK_TOP + (float)GFX_LINE_H, 0.7f, 0xFFD0D0D0u, 1);
    }
    ub_line(quick_n ? "Left/Right: Change  Y: Remove  B: Close" : "B: Close", QUICK_X + 16.0f, quick_height() - 40.0f, 0.7f, 0xFFD0D0D0u);
}

static void
draw_datetime(void) {
    static const char* const help[4] = {"Set Date/Time. L/R on the", "controller moves the cursor.", "U/D on the controller", "changes the settings."};
    char text[24];
    bscene_draw_panel(&menu.scene, BDT_PANEL_X, BDT_PANEL_Y, BDT_PANEL_W, BDT_PANEL_H, screen_accent(), gfx_sink());
    for (int i = 0; i < 4; i++) {
        gfx_text(help[i], 320.0f - (float)gfx_text_width(help[i]) / 2.0f, BDT_PANEL_Y + 12.0f + (float)i * 26.0f, 0.5f,
                 0xFFFFFFFFu, 1);
    }
    bdt_draw(&dtedit, gfx_sink());
    /* every number centred over and under its arrow, the separators halfway between the numbers */
    for (int pos = 0; pos < 5; pos++) {
        int f = bdt_field_at(&dtedit, pos);
        snprintf(text, sizeof(text), f == BDT_YEAR ? "%04d" : "%02d", bdt_field_value(&dtedit, f));
        float cx = bdt_field_center_px(&dtedit, f);
        gfx_text(text, cx - (float)gfx_text_width(text) / 2.0f, BDT_TEXT_Y, 0.5f, 0xFFFFFFFFu, 1);
        if (pos < 4 && pos != 2) {
            const char* sep = pos == 3 ? ":" : "/";
            float nx = bdt_field_center_px(&dtedit, bdt_field_at(&dtedit, pos + 1));
            gfx_text(sep, (cx + nx) / 2.0f - (float)gfx_text_width(sep) / 2.0f, BDT_TEXT_Y, 0.5f, 0xFFFFFFFFu, 1);
        }
    }
    /* the names are written over the right half of the green ovals, a little lower (as in the BIOS) */
    gfx_text("Select", BDT_BUTTON_X + 9.0f, BDT_SELECT_Y - 14.0f, 0.5f, 0xFFD0D0D0u, 0);
    gfx_text("Cancel", BDT_BUTTON_X + 9.0f, BDT_CANCEL_Y - 14.0f, 0.5f, 0xFFD0D0D0u, 0);
}

/* The mouse pointer: the BIOS' green arrow (model 35, the scroll arrows of its lists) with its tip to the top left,
 * on the pointer position, nearer than everything else.
 *
 * The model is drawn where it always is -- the middle of the screen, unturned, so it is lit exactly as the BIOS
 * lights its down arrow, and the scene's output cache sends the same 7 triangles again every frame -- and this sink
 * turns those by 225 degrees in the picture and moves them to the pointer. */
#define POINTER_NEAR 400.0f /* 1/300 -> 1.33 */

typedef struct {
    const bscene_sink* out;
    float c, s, dx, dy;
} pointer_xform;

static void
pointer_triangle(void* user, const bscene_vtx v[3], bscene_texref tex) {
    const pointer_xform* p = (const pointer_xform*)user;
    bscene_vtx w[3];
    for (int i = 0; i < 3; i++) {
        float x = v[i].x - 320.0f, y = v[i].y - 240.0f;
        w[i] = v[i];
        w[i].x = 320.0f + p->dx + x * p->c + y * p->s;
        w[i].y = 240.0f + p->dy - x * p->s + y * p->c;
        /* nearer than anything else on the screen (the PVR sorts by depth): models brought forward by near_sink are
         * at ~0.01, text and panels at most ~0.7; scaling keeps the order of the pointer's own polygons */
        w[i].invw = v[i].invw * POINTER_NEAR;
    }
    p->out->triangle(p->out->user, w, tex);
}

/* ---- The BIOS screensaver ----------------------------------------------------------------------------------------
 * As the boot ROM does it (KATANA 1.01d): script 0's object 0x122 is a 9 x 7 grid mesh (cells of 6.3 units, at z -312.5,
 * the plain white texture GBIX 1) in front of everything, with the grid mesh deformers 6 (0x8C0169EA) and 7 (0x8C016A80).
 * Its delays are set at 0x8C0145C0: 36000 frames at 60 Hz, 30000 at 50 Hz (10 minutes either way).
 *   1. no input for 10 minutes: deformer 6 blackens the screen, alpha 0 -> 140 one step a frame;
 *   2. 10 more minutes: alpha 140 -> 220, then deformer 7: six balls of light (red, green, blue, yellow, magenta, white)
 *      drift along Catmull-Rom splines through random points, coloured onto the grid's corners (300 / distance - 20 each,
 *      added up, 0..160 a channel) over the 220 of black;
 *   3. any input: the light goes, the black fades out 4 steps a frame, and the 10 minutes start again.
 * The input that wakes it is not passed on while the screen is dimmed.
 * The 10 minutes are a setting here (Settings > Display > Screensaver, 10 the default, Off: never). While music plays the lights come after
 * the first wait and move with it (vs_lights). */
#define SS_COLS 9
#define SS_ROWS 7
typedef struct {
    float pos[3], t;
    float c[3][4]; /* the spline's control points, per axis */
} ss_ball;
static struct {
    int phase; /* 0 waiting, 1 dimming to 140, 2 holding, 3 dimming to 220, 4 lights, 5 waking */
    int var0, wait;
    uint32_t seed;
    ss_ball ball[6];
} ss = {0, 0, -1, 1, {{{0}}}};

static int
ss_rand(void) { /* the BIOS's rand (0x8C0297E0) */
    ss.seed = ss.seed * 0x41C64E6Du + 0x3039u;
    return (int)((ss.seed >> 16) & 0x7FFF);
}

static float
ss_rnd(float span, float base) {
    return (float)ss_rand() / 32768.0f * span + base;
}

static int
ss_delay(void) {
    return np_saver_minutes() * 60 * (video_refresh_hz() <= 50 ? 50 : 60); /* 0: off */
}

static void
ss_balls_init(void) {
    ss.seed ^= (uint32_t)timer_ms_gettime64();
    for (int b = 0; b < 6; b++) {
        ss_ball* o = &ss.ball[b];
        for (int k = 0; k < 4; k++) {
            o->c[0][k] = ss_rnd(48.0f, -24.0f);
            o->c[1][k] = ss_rnd(32.0f, -16.0f);
            o->c[2][k] = ss_rnd(1.0f, 7.5f);
        }
        o->t = 0.0f;
    }
}

static void
ss_ball_step(ss_ball* o) { /* 0x8C016F00 */
    const float t = o->t, t2 = t * t, t3 = t2 * t;
    const float w0 = 0.5f * (2.0f * t2 - t - t3), w1 = 1.5f * t3 - 2.5f * t2 + 1.0f, w2 = 0.5f * t - 1.5f * t3 + 2.0f * t2,
                w3 = 0.5f * (t3 - t2);
    for (int a = 0; a < 3; a++) {
        o->pos[a] = o->c[a][1] * w1 + o->c[a][0] * w0 + o->c[a][2] * w2 + o->c[a][3] * w3;
    }
    float nt = t + 0.005f;
    if (nt >= 1.0f) {
        nt -= 1.0f;
        for (int a = 0; a < 3; a++) {
            o->c[a][0] = o->c[a][1];
            o->c[a][1] = o->c[a][2];
            o->c[a][2] = o->c[a][3];
        }
        o->c[0][3] = ss_rnd(48.0f, -24.0f);
        o->c[1][3] = ss_rnd(32.0f, -16.0f);
        o->c[2][3] = ss_rnd(6.0f, 1.1f);
    }
    o->t = nt;
}

/* Once a frame with whether there was any input; 1 when that input only woke the screen up */
static int
ss_step(int input) {
    static int minutes = -1;
    if (ss.wait < 0 || minutes != np_saver_minutes()) { /* the first time, and when the setting has changed */
        minutes = np_saver_minutes();
        ss.wait = ss_delay();
    }
    if (ss.phase == 5) { /* waking: the BIOS ignores the pad meanwhile */
        ss.var0 -= 4;
        if (ss.var0 <= 0) {
            ss.var0 = 0;
            ss.phase = 0;
            ss.wait = ss_delay();
        }
        return input;
    }
    if (input) {
        const int shown = ss.var0 > 0;
        if (shown) {
            ss.phase = 5;
        } else {
            ss.phase = 0;
            ss.wait = ss_delay();
        }
        return shown;
    }
    switch (ss.phase) {
        case 0:
            if (minutes && --ss.wait <= 0) {
                ss.phase = 1;
            }
            break;
        case 1:
            if (ss.var0 >= 140) {
                ss.phase = 2;
                ss.wait = vs_music() ? 1 : ss_delay(); /* with music the lights come at once */
            } else {
                ss.var0++;
            }
            break;
        case 2:
            if (--ss.wait <= 0) {
                ss.phase = 3;
            }
            break;
        case 3:
            if (++ss.var0 >= 220) {
                ss.var0 = 220;
                ss.phase = 4;
                ss_balls_init();
            }
            break;
        case 4:
            for (int b = 0; b < 6; b++) {
                ss_ball_step(&ss.ball[b]);
            }
            break;
    }
    return 0;
}

/* now, not after ten minutes (the radio's More) */
static void
ss_start(void) {
    ss.phase = 1;
    ss.var0 = 1;
}

static void
ss_draw(void) {
    if (ss.var0 <= 0) {
        return;
    }
    if (ss.phase != 4) { /* deformer 6: the grid black, alpha var0 */
        gfx_rect(-40.0f, -40.0f, 720.0f, 560.0f, 1.0f, (uint32_t)ss.var0 << 24);
        return;
    }
    /* deformer 7: the grid's corners coloured by the six balls (each 300 / distance - 20), alpha 220 */
    static const uint8_t mix[6][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {1, 0, 1}, {1, 1, 1}};
    static bscene_vtx v[SS_COLS + 1][SS_ROWS + 1];
    const float pxu = BSCENE_FOCAL / 312.5f; /* pixels per unit at the grid's depth */
    { /* with music: the same lights, moved by it (the order of the colours is the visualizers') */
        static const uint8_t order[6] = {0, 3, 1, 2, 4, 5};
        float at[6][3];
        for (int b = 0; b < 6; b++) {
            const ss_ball* o = &ss.ball[order[b]];
            at[b][0] = 320.0f + o->pos[0] * pxu, at[b][1] = 240.0f - o->pos[1] * pxu, at[b][2] = o->pos[2] * pxu;
        }
        if (vs_lights((const float(*)[3]) at, gfx_sink())) {
            return;
        }
    }
    const int half_w = SS_COLS * 63 / 2, half_h = SS_ROWS * 63 / 2;
    for (int i = 0; i <= SS_COLS; i++) {
        for (int j = 0; j <= SS_ROWS; j++) {
            const float x = (float)(i * 63 - half_w) / 10.0f, y = (float)(j * 63 - half_h) / 10.0f;
            float col[3] = {0.0f, 0.0f, 0.0f};
            for (int b = 0; b < 6; b++) {
                const ss_ball* o = &ss.ball[b];
                const float dx = x - o->pos[0], dy = y - o->pos[1], d2 = dx * dx + dy * dy + o->pos[2] * o->pos[2];
                const float f = 300.0f / sqrtf(d2) - 20.0f;
                for (int k = 0; k < 3; k++) {
                    if (mix[b][k]) {
                        col[k] += f;
                    }
                }
            }
            uint32_t argb = 220u << 24;
            for (int k = 0; k < 3; k++) {
                const float c = col[k] < 0.0f ? 0.0f : (col[k] > 160.0f ? 160.0f : col[k]);
                argb |= (uint32_t)c << (16 - 8 * k);
            }
            bscene_vtx* p = &v[i][j];
            p->x = 320.0f + x * pxu;
            p->y = 240.0f - y * pxu;
            p->invw = 1.0f;
            p->u = p->v = 0.0f;
            p->argb = argb;
            p->oargb = 0;
        }
    }
    const bscene_sink* sk = gfx_sink();
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    for (int i = 0; i < SS_COLS; i++) {
        for (int j = 0; j < SS_ROWS; j++) {
            bscene_vtx t1[3] = {v[i][j], v[i + 1][j], v[i][j + 1]};
            bscene_vtx t2[3] = {v[i + 1][j], v[i + 1][j + 1], v[i][j + 1]};
            sk->triangle(sk->user, t1, none);
            sk->triangle(sk->user, t2, none);
        }
    }
}

static void
draw_pointer(void) {
    if (!pointer.visible) {
        return;
    }
    float ux = (float)pointer.x;
    if (sf_aspect[0] == ASPECT_WIDE) {
        ux = 320.0f + (ux - 320.0f) / 0.75f; /* the picture is squeezed: place it where the screen shows it */
    }
    float tip = 13.6f * 0.7071f; /* the tip is 13.6 px from the model's origin, up and to the left once turned */
    static pointer_xform px;
    px.out = gfx_sink();
    px.c = -0.70710678f; /* 225 degrees, as a turn of the model about the view axis */
    px.s = -0.70710678f;
    px.dx = ux + tip - 320.0f;
    px.dy = (float)pointer.y + tip - 240.0f;
    bscene_sink sink = {&px, pointer_triangle, NULL, NULL, NULL};
    bvm_obj o;
    memset(&o, 0, sizeof(o));
    o.active = 1;
    o.flags = BVM_F_MODEL;
    o.model = 35;
    o.texlist = 35;
    o.pos[2] = -300.0f; /* 4000 / 300 pixels per unit */
    o.scale_tw[0].cur = o.scale_tw[1].cur = o.scale_tw[2].cur = 1.1f;
    menu.scene.parts = BSCENE_PART_MODEL;
    bscene_draw_object(&menu.scene, &o, &sink);
    menu.scene.parts = BSCENE_PART_ALL;
}

/* Debug: Y on the main screen (overlay on) isolates what costs time, one mode per press, the name is in the overlay. */
static int debug_iso;
static const char* const iso_names[] = {"normal", "no clouds", "no icons", "nothing", "CPU sorted", "built, not sent", "no cache"};
#define ISO_MODES 7

static void
null_tri(void* user, const bscene_vtx v[3], bscene_texref tex) {
    (void)user; (void)v; (void)tex;
}

static void
null_text(void* user, const bvm_obj* obj, float x, float y, float invw) {
    (void)user; (void)obj; (void)x; (void)y; (void)invw;
}

static const bscene_sink null_sink = {NULL, null_tri, null_text, NULL, NULL};

static const char*
log_label(void) {
    static char label[20];
    switch (screen) {
        case SCREEN_MAIN: snprintf(label, sizeof(label), "main/%s", iso_names[debug_iso]); return label;
        case SCREEN_GAMES:
            return options_open ? "games/options" : viewer_open ? "games/viewer" : (recent_open ? "games/recent" : "games");
        case SCREEN_SETTINGS: return "settings";
        case SCREEN_DATETIME: return "date/time";
        case SCREEN_FILE: return "file";
        case SCREEN_MUSIC: return "cd player";
        case SCREEN_INTERNET: return "internet";
        case SCREEN_RADIO: return "radio";
        case SCREEN_CTRL: return "controller";
    }
    return "?";
}

/* The debug log page: B opens it on the main screen while the overlay is on. */
static void
draw_report(void) {
    const float Z = 0.9f, ZT = 0.95f;
    gfx_rect(0.0f, 0.0f, 640.0f, 480.0f, Z, 0xFF101828u);
    if (report_page == 1) {
        char l[48], r[48];
        gfx_text_scaled("Debug log   fps/min  tris   ms: sync build wait gpu ta", 16.0f, 6.0f, ZT, 0xFFF0E060u, 0.62f);
        gfx_text_scaled("v = vertices  h = headers  a/p = PVR/CPU sorted", 16.0f, 22.0f, ZT, 0xFFA0A0A0u, 0.62f);
        int n = dbglog_count();
        for (int i = 0; i < n && i < 16; i++) {
            dbglog_row(i, l, r, sizeof(l));
            float y = 44.0f + (float)i * 21.0f;
            gfx_text_scaled(l, 16.0f, y, ZT, 0xFFFFFFFFu, 0.8f);
            gfx_text_scaled(r, 262.0f, y, ZT, 0xFFD0E0FFu, 0.8f);
        }
        if (n > 16) {
            snprintf(l, sizeof(l), "+%d more (in the QR code)", n - 16);
            gfx_text_scaled(l, 16.0f, 44.0f + 16.0f * 21.0f, ZT, 0xFFA0A0A0u, 0.8f);
        }
        dbglog_boot_lines(l, r, sizeof(l));
        gfx_text_scaled(l, 16.0f, 408.0f, ZT, 0xFFD0E0FFu, 0.62f);
        gfx_text_scaled(r, 16.0f, 424.0f, ZT, 0xFFD0E0FFu, 0.62f);
        int fp = serial_log_flash_progress();
        if (fp >= 0 && fp <= 100) {
            snprintf(l, sizeof(l), "Sending the flash ROM to serial: %d%%", fp);
        } else {
            snprintf(l, sizeof(l), "B: QR code  A: clear  X: flash to serial%s", fp > 100 ? " (sent)" : "");
        }
        gfx_text_scaled(l, 16.0f, 452.0f, ZT, 0xFFA0A0A0u, 0.8f);
    } else {
        static uint8_t modules[QR_MAX_SIZE * QR_MAX_SIZE];
        static char text[2800];
        static int size;
        if (!report_built) {
            char info[40];
            snprintf(info, sizeof(info), "%s %s", console_is_pal() ? "PAL" : "NTSC", sf_aspect[0] == ASPECT_WIDE ? "16:9" : "4:3");
            int len = dbglog_text(text, sizeof(text), info);
            size = qr_encode((const uint8_t*)text, len, modules);
            report_built = 1;
        }
        if (size) {
            int px = 440 / (size + 8);
            if (px < 2) px = 2;
            float side = (float)((size + 8) * px);
            float x0 = (640.0f - side) / 2.0f, y0 = (480.0f - side) / 2.0f;
            gfx_rect(x0, y0, side, side, ZT, 0xFFFFFFFFu);
            for (int y = 0; y < size; y++) {
                int x = 0;
                while (x < size) { /* a run of dark modules is one rectangle */
                    if (!modules[y * size + x]) {
                        x++;
                        continue;
                    }
                    int x1 = x;
                    while (x1 < size && modules[y * size + x1]) x1++;
                    gfx_rect(x0 + (float)((x + 4) * px), y0 + (float)((y + 4) * px), (float)((x1 - x) * px), (float)px, 0.97f,
                             0xFF000000u);
                    x = x1;
                }
            }
        } else {
            gfx_text_scaled("Too much to show as a QR code", 16.0f, 200.0f, ZT, 0xFFFFFFFFu, 0.8f);
        }
        gfx_text_scaled("B: close   (scan it, paste the text)", 16.0f, 456.0f, ZT, 0xFFA0A0A0u, 0.8f);
    }
}

/* Behind every screen: the BIOS's waves, or while music plays the visualizer. */
static void
draw_background(const bscene_sink* sink) {
    vs_draw_waves(&menu.bg, 0, sink);
    if (vs_background()) {
        vs_draw(0, sink);
    }
}

/* ---- The Internet sheet: START on the main menu lets the grey bar slide down to the bottom of the screen, and the
 * Internet screen comes down behind it (ui_internet.c). Its objects live in a menu of their own, so the main menu is still there under it. */
#define SHEET_FRAMES 26
static bmenu net_menu;
static int sheet_ready;     /* net_menu is set up */
static int sheet_t;         /* frames down, 0 up ... SHEET_FRAMES down */
static int sheet_way;       /* 1 sliding down, -1 up, 0 at rest */
static screen_t sheet_from; /* the screen under it: START opens it from every one and leads back to the same place */
static void draw_screen(void);

/* The grey bar as it was on the main menu, for the screens that do not have it: there it comes in from above the screen. */
#define BAR_AWAY_PX (-72.0f)
static bvm_obj bar_copy;
static int have_bar_copy;

static bvm_obj*
header_bar(void) {
    bvm_obj* bar = bvm_find(&menu.vm, BMENU_ID_HEADER);
    return bar ? bar : have_bar_copy ? &bar_copy : NULL;
}

/* The bar moved down by dy pixels, with the logo and the clock on it. */
static void
draw_bar_at(float dy) {
    bvm_obj* bar = header_bar();
    gfx_set_shift_y(dy);
    if (bar) {
        menu.scene.parts = BSCENE_PART_ALL;
        bscene_draw_object(&menu.scene, bar, gfx_sink());
    }
    update_logo_mode();
    gfx_logo_badge();
    gfx_set_shift_y(0.0f);
}

static void
sheet_open(void) {
    if (!sheet_ready) {
        bmenu_init(&net_menu, menu.rom, NULL);
        sheet_ready = 1;
    }
    uin_open(&net_menu);
    sheet_t = 0;
    sheet_way = 1;
    sheet_from = screen;
    update_clock(); /* its picture may be gone with the main menu */
    screen = SCREEN_INTERNET;
}

static void
sheet_close(void) {
    sheet_way = -1;
}

/* One 60 Hz frame. */
static void
sheet_step(void) {
    sheet_t += sheet_way;
    if (sheet_t >= SHEET_FRAMES) {
        sheet_t = SHEET_FRAMES;
        sheet_way = 0;
    } else if (sheet_t <= 0) {
        sheet_t = 0;
        sheet_way = 0;
        screen = sheet_from;
    }
    if (screen == SCREEN_INTERNET) {
        bmenu_update(&net_menu);
    }
}

/* How far down the bar is, in pixels: it starts fast and settles softly, both ways. */
static float
sheet_px(void) {
    const float t = (float)(sheet_way < 0 ? SHEET_FRAMES - sheet_t : sheet_t) / SHEET_FRAMES, r = 1.0f - t, e = 1.0f - r * r * r;
    return (sheet_way < 0 ? 1.0f - e : e) * UIN_SHEET_H;
}

/* What a sheet covers while it moves: the screen as it was, without the bar (that is on the sheet). */
static void
draw_under_sheet(screen_t under) {
    const screen_t now = screen;
    bvm_obj* bar = bvm_find(&menu.vm, BMENU_ID_HEADER);
    if (bar) {
        bar->flags |= BVM_F_HIDE;
    }
    screen = under;
    draw_screen();
    screen = now;
    if (bar) {
        bar->flags &= ~(uint32_t)BVM_F_HIDE;
    }
}

/* The grey of a sheet down to the bar at dy: wider than the screen for 16:9, and on under the bar. */
static void
draw_sheet_ground(float dy) {
    const uint32_t grey = uis_dark() ? 0xFF000000u | bg_palette_bar_dark() : 0xFFB4B1B4u; /* the bar's own colour */
    gfx_rect(-120.0f, dy - UIN_SHEET_H, 880.0f, UIN_SHEET_H + 100.0f, SHEET_Z, grey);
    gfx_rect(-120.0f, dy - 1.0f, 880.0f, 1.0f, SHEET_Z + 0.0001f, 0x30000000u); /* the bar's upper edge */
}

/* From where the bar was to `down`, `part` of the way: on the main menu it starts in its place, elsewhere above the screen. */
static float
bar_px(screen_t under, float part, float down) {
    const float up = under == SCREEN_MAIN ? 0.0f : BAR_AWAY_PX;
    return up + (down - up) * part;
}

static void
draw_sheet(void) {
    const float dy = bar_px(sheet_from, sheet_px() / UIN_SHEET_H, UIN_SHEET_H);
    if (sheet_way) { /* the screen is still to be seen under it */
        draw_under_sheet(sheet_from);
        gfx_set_on_top(GFX_TOP_SHEET);
    }
    gfx_set_shift_y(dy - UIN_SHEET_H);
    draw_sheet_ground(UIN_SHEET_H);
    net_menu.scene.header_bar_argb = menu.scene.header_bar_argb;
    net_menu.hw_autosort = menu.hw_autosort;
    uin_draw();
    draw_bar_at(dy);
    gfx_set_on_top(GFX_TOP_NONE);
}

/* START, on every screen: the Internet. */
static void
go_internet(void) {
    if (sf_dcnow[0] == DCNOW_OFF) {
        sound_sfx(BAUDIO_SFX_ERROR);
        show_notice("Online features are off (Settings)");
    } else if (screen == SCREEN_FILE && uif_busy()) { /* a save is being copied or deleted: that comes first */
        sound_sfx(BAUDIO_SFX_ERROR);
    } else {
        sound_sfx(BAUDIO_SFX_ENTER);
        sheet_open();
    }
}

/* ---- quick settings, the sheet's part ---- */
static void
quick_show(void) {
    quick_n = uis_quick(quick_rows);
    quick_sel = 0;
    quick_t = 0;
    quick_open = 1;
    sound_sfx(BAUDIO_SFX_ENTER);
}

/* Over the screen that draw_screen() has drawn (the main menu without its bar). */
static void
draw_quick_sheet(void) {
    const float r = 1.0f - (float)quick_t / QUICK_FRAMES, h = quick_height();
    const float dy = bar_px(screen, 1.0f - r * r * r, h);
    gfx_set_on_top(GFX_TOP_SHEET);
    gfx_set_shift_y(dy - h);
    draw_sheet_ground(h);
    bscene_draw_panel(&menu.scene, QUICK_X, 26.0f, QUICK_W, h - 32.0f, BMENU_ACCENT_SETTINGS, gfx_sink());
    draw_quick();
    draw_bar_at(dy);
    gfx_set_on_top(GFX_TOP_NONE);
}

/* Twice a second: the controllers and memory cards that are plugged in, for the visualizers. */
static void
plugged_tick(void) {
    static int wait;
    if (--wait > 0) {
        return;
    }
    wait = 30;
    int pads = 0, cards = 0;
    for (int d = 0; d < 12; d++) {
        const maple_device_t* dev = maple_enum_dev(d / 3, d % 3);
        if (!dev || !dev->valid) {
            continue;
        }
        if (d % 3 == 0 && (dev->info.functions & MAPLE_FUNC_CONTROLLER)) {
            pads |= 1 << (d / 3);
        } else if (d % 3 && (dev->info.functions & MAPLE_FUNC_MEMCARD)) {
            cards |= 1 << (d / 3 * 2 + d % 3 - 1);
        }
    }
    vs_plugged(pads, cards);
}

/* The screen that `screen` names, with what is open on it. */
static void
draw_screen(void) {
    if (screen == SCREEN_MAIN) {
        const bscene_sink* ms = debug_iso == 5 ? &null_sink : gfx_sink();
        if (debug_iso != 1 && debug_iso != 3) {
            draw_background(ms);
        }
        if (debug_iso != 2 && debug_iso != 3) {
            bmenu_draw_objects(&menu, ms);
        }
        if (!quick_open && !quick_t && !(sheet_way && sheet_ready)) { /* else the bar is on the sheet */
            update_logo_mode();
            gfx_logo_badge();
        }
    } else if (screen == SCREEN_SETTINGS) {
        draw_background(gfx_sink());
        draw_settings();
    } else if (screen == SCREEN_DATETIME) {
        draw_background(gfx_sink());
        draw_datetime();
    } else if (screen == SCREEN_FILE) {
        draw_background(gfx_sink());
        uif_draw();
        if (vmu_menu_open) {
            draw_vmu_menu();
        }
        if (browse_open) {
            draw_browse();
        }
    } else if (screen == SCREEN_CTRL) {
        draw_background(gfx_sink());
        uic_draw();
    } else if (screen == SCREEN_MUSIC) {
        draw_background(gfx_sink());
        bcd_draw(&cdp, gfx_sink());
    } else if (screen == SCREEN_RADIO) {
        if (!urd_full_screen()) {
            draw_background(gfx_sink());
        } else {
            vs_draw_waves(&menu.bg, 1, gfx_sink());
        }
        urd_draw();
    } else {
        draw_background(gfx_sink());
        if (screen == SCREEN_GAMES) {
            draw_games();
            if (recent_open) {
                if (popup_favorites) {
                    draw_popup("Favorites", "A: start  Y: remove  B: close", favorites_count(), recent_row, recent_name, NULL);
                } else {
                    draw_popup("Recently played", "A: start  Y: remove  X: clear", history_recent_count(), recent_row, recent_name, NULL);
                }
            }
            if (options_open) {
                draw_options();
            }
            if (viewmenu_open) {
                draw_popup("View", "A: choose   B: close", 5, viewmenu_row, viewmenu_name, NULL);
            }
        }
    }
}

static void
draw_frame(void) {
    uint32_t top, bottom;
    uint64_t t0 = timer_us_gettime64();
    gfx_set_aspect(sf_aspect[0] == ASPECT_WIDE);
    dcbg_gradient(&menu.bg, &top, &bottom);
    uis_background(&top, &bottom);
    {
        vs_ground(screen == SCREEN_RADIO && urd_full_screen(), &top, &bottom);
    }
    bscene_set_background_tint(uis_wave_tint());
    gfx_set_dark(uis_dark());
    if (uis_dark() != (menu.scene.header_bar_argb != 0)) { /* the cached header drawing has this in its key */
        menu.scene.header_bar_argb = uis_dark() ? bg_palette_bar_dark() : 0;
    }
    {
        uint32_t border = blend_color(START_COLOR, 0xFF000000u, fade_step < 0 ? 0 : fade_step);
        vid_border_color((int)((border >> 16) & 0xFF), (int)((border >> 8) & 0xFF), (int)(border & 0xFF));
    }
    if (fade_step < FADE_STEPS) {
        top = blend_color(START_COLOR, top, fade_step < 0 ? 0 : fade_step);
        bottom = blend_color(START_COLOR, bottom, fade_step < 0 ? 0 : fade_step);
    }
    /* The BIOS draws its menus with the PVR sorting the translucent polygons per pixel: where an icon's parts and
     * its two copies overlap, the farther layer is always blended first. The CD player needs it too: the pictures on
     * its buttons are separate polygons in front of the buttons, and sent first in presort mode their transparent
     * parts would hide the buttons. Every screen's BACK marker needs it as well: its blinking frame sits at the
     * button's depth, and in presort mode the PVR's depth test drops it behind the button. Measured on hardware the
     * PVR takes the same ~9 ms a frame either way. */
    {
        int hw = gfx_set_autosort(screen == SCREEN_MAIN ? (debug_iso == 4 ? 0 : GFX_MAIN_AUTOSORT) : 1);
        menu.hw_autosort = hw; /* not sorted by the PVR: the CPU sorter takes over */
    }
    const int full = screen == SCREEN_RADIO && urd_full_screen();
    plugged_tick();
    vs_tick(full);
    gfx_set_ground_far(!full && vs_background());
    gfx_begin_frame(top, bottom);
    gfx_text_front_only((svmu_active() ? svmu_line_count() : win_lines()) >= WINDOW_LARGE);
    phase_us[0] += timer_us_gettime64() - t0;

    if (screen == SCREEN_INTERNET) {
        draw_sheet();
    } else if (quick_open || quick_t) {
        draw_under_sheet(screen);
        draw_quick_sheet();
    } else {
        draw_screen();
    }
    if (svmu_active() || win_open()) {
        gfx_text_front_only(0);
        svmu_active() ? draw_svmu() : draw_win();
    }
    if (show_debug) {
        if (screen == SCREEN_MAIN) {
            gfx_text(status_line, TEXT_X, STATUS_Y, 0.5f, 0x80FFFFFFu, 0);
            gfx_text(logo_line, TEXT_X, STATUS_Y - 28.0f, 0.5f, 0x80FFFFFFu, 0);
            if (debug_iso) {
                char iso[32];
                snprintf(iso, sizeof(iso), "Y: %s", iso_names[debug_iso]);
                gfx_text(iso, TEXT_X, FPS_Y - 84.0f, 0.5f, 0xFFF0E060u, 0);
            }
        }
        gfx_text(fps_text, TEXT_X, FPS_Y - 56.0f, 0.5f, 0xFFFFFFFFu, 0);
        gfx_text(perf_text[0], TEXT_X, FPS_Y - 28.0f, 0.5f, 0xFFFFFFFFu, 0);
        gfx_text(perf_text[1], TEXT_X, FPS_Y, 0.5f, 0xFFFFFFFFu, 0);
        gfx_text(perf_text[2], TEXT_X, FPS_Y + 28.0f, 0.5f, 0xFFFFFFFFu, 0);
    }
    if (notice_frames > 0 && notice_text) {
        gfx_text(notice_text, TEXT_X, screen == SCREEN_MAIN ? NOTICE_Y_MAIN : NOTICE_Y_PANEL, 0.5f, 0xFFFFFFFFu, 1);
    }
    if (screen == SCREEN_MAIN || screen == SCREEN_GAMES) { /* a starred player, game or event that is on (Internet screen, Y): about 20 seconds */
        char star_note[64];
        if (online_notice_get(star_note, sizeof(star_note))) {
            gfx_text(star_note, TEXT_X, (screen == SCREEN_MAIN ? NOTICE_Y_MAIN : NOTICE_Y_PANEL) - 30.0f, 0.5f, 0xFFF0E060u, 1);
        }
    }
    if (report_page) {
        draw_report();
    }
    if (bench_status()[0]) { /* only while settling between steps, never in a measured frame */
        gfx_text(bench_status(), TEXT_X, STATUS_Y, 0.5f, 0xFFF0E060u, 1);
    }
    gfx_set_on_top(GFX_TOP_CURSOR);
    draw_pointer();
    ss_draw(); /* the screensaver, over everything */
    gfx_set_on_top(GFX_TOP_NONE);
    phase_us[2] += timer_us_gettime64() - t0;
    build_us_sum += timer_us_gettime64() - t0;
    gfx_end_frame();
}

static void
handle_report(button_t b) {
    if (b == BTN_B || b == BTN_START) {
        report_page = report_page == 1 ? 2 : 0;
        sound_sfx(BAUDIO_SFX_CANCEL);
    } else if (b == BTN_A && report_page == 1) {
        dbglog_clear();
        sound_sfx(BAUDIO_SFX_ENTER);
    } else if (b == BTN_X && report_page == 1) {
        /* the whole flash ROM as hex over the coder's cable, for decoding what the browsers save */
        sound_sfx(serial_log_flash_start() == 0 ? BAUDIO_SFX_ENTER : BAUDIO_SFX_ERROR);
    }
}

static int settings_tab; /* the tab Settings was left on */

static void
settings_open_tab(int tab) {
    settings_tab = page.tab = tab;
    uis_open_group(tab);
    bpage_set_rows(&page, uis_count());
}

static void
open_settings(int tab) {
    bpage_open_tabs(&page, &menu, UIS_GROUPS);
    page.pal = console_is_pal();
    settings_open_tab(tab);
    screen = SCREEN_SETTINGS;
}

static void
open_cd_player(void) {
    bcd_open(&cdp, &menu, 1, 0, 0); /* the disc of the drive is shown; nothing to play */
    cdp.pal = console_is_pal();
    screen = SCREEN_MUSIC;
}

static void
handle_main(button_t b) {
    switch (b) {
        case BTN_UP:
            if (bmenu_move(&menu, BMENU_UP)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_DOWN:
            if (bmenu_move(&menu, BMENU_DOWN)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_LEFT:
            if (bmenu_move(&menu, BMENU_LEFT)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_RIGHT:
            if (bmenu_move(&menu, BMENU_RIGHT)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_X:
            uis_snapshot();
            quick_show();
            break;
        case BTN_A:
            if (menu.selected == ICON_PLAY) {
                sound_sfx(BAUDIO_SFX_ENTER);
                if (!games_opened) {
                    games_opened = 1;
                    int row = history_restore();
                    if (row >= 0) {
                        uil_goto_real(row);
                    }
                }
                blist_open(&glist, &menu, UIL_VISIBLE, uil_count());
                glist.side = 1;
                viewer_open = 0;
                options_open = 0;
                viewmenu_open = 0;
                blist_set_cursor(&glist, uil_cursor());
                screen = SCREEN_GAMES;
            } else if (menu.selected == ICON_FILE) {
                sound_sfx(BAUDIO_SFX_ENTER);
                uif_open(&menu);
                uif_set_pal(console_is_pal());
                vmu_menu_open = 0;
                screen = SCREEN_FILE;
            } else if (menu.selected == ICON_SETTINGS) {
                sound_sfx(BAUDIO_SFX_ENTER);
                uis_snapshot();
                open_settings(settings_tab);
            } else if (menu.selected == ICON_MUSIC && uis_radio()) {
                sound_sfx(BAUDIO_SFX_ENTER);
                urd_open(&menu, console_is_pal());
                screen = SCREEN_RADIO;
            } else if (menu.selected == ICON_MUSIC) {
                sound_sfx(BAUDIO_SFX_ENTER);
                open_cd_player();
            } else {
                sound_sfx(BAUDIO_SFX_ERROR);
                show_notice("Not available yet");
            }
            break;
        default: break;
    }
}

/* ---- Serial VMU: before a game starts its VMU image is restored from the serial SD card (serial_vmu.c); at the next start
 * the VMU is backed up to the card. A popup shows the progress and asks what to do when something is not as expected. */
static const gd_item* svmu_item; /* the game that starts when the restore is done (NULL for the backup at start-up) */
static int svmu_mount;           /* an exit to the BIOS puts the game's image in the drive first */
static int window_over = 1;      /* the mouse is on a choice of the window (a click elsewhere does nothing) */

static int
svmu_active(void) {
    return svmu_phase_get() != SVMU_OFF;
}

static void
launch_failed(void) {
    sound_sfx(BAUDIO_SFX_ERROR);
    show_notice("Could not start the game");
}

/* Starts a game. Returns 1 if the Serial VMU restore went first (the game starts when it is done), 0 if the game was started
 * here and only returned because the launch failed. */
static int
start_game(const gd_item* g) {
    if (svmu_applies(g)) {
        svmu_item = g;
        svmu_begin_restore(g, SVMU_GO_GAME);
        return 1;
    }
    launch_disc(g);
    return 0;
}

static void
draw_svmu(void) {
    draw_window("Serial VMU", svmu_line_count(), svmu_line, svmu_row());
}

static void
handle_svmu(button_t b) {
    if (svmu_phase_get() != SVMU_ASK) {
        return; /* busy: nothing to choose */
    }
    switch (b) {
        case BTN_UP:
        case BTN_DOWN:
            if (svmu_move(b == BTN_UP ? -1 : 1)) {
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_A:
            if (pointer.clicked && !window_over) {
                break;
            }
            sound_sfx(BAUDIO_SFX_CONFIRM);
            svmu_accept();
            break;
        case BTN_B:
            sound_sfx(BAUDIO_SFX_CANCEL);
            svmu_back();
            break;
        default: break;
    }
}

/* Once per frame: the copy's progress, and what to do when it is over. */
static void
svmu_tick(void) {
    svmu_step();
    if (svmu_phase_get() == SVMU_LAUNCH) {
        const gd_item* g = svmu_item;
        svmu_item = NULL;
        svmu_finish();
        if (g) {
            sound_sfx(BAUDIO_SFX_ENTER);
            switch (svmu_action_get()) { /* all of them only return if the launch failed */
                case SVMU_GO_CHEATS: launch_cheats(g); break;
                case SVMU_GO_EXIT: launch_exit_to_bios(g, svmu_mount, 0); break;
                default: launch_disc(g); break;
            }
            launch_failed();
        }
    } else if (svmu_phase_get() == SVMU_CLOSE) {
        svmu_item = NULL;
        svmu_finish();
        int dev = svmu_take_loaded(); /* the save browser's copy is done */
        if (dev >= 0) {
            static char text[40]; /* the notice keeps the pointer */
            char slot[3];
            vmu_slot_name(dev, slot);
            snprintf(text, sizeof(text), "Save copied to VMU %s", slot);
            show_notice(text);
            uif_reload_card(dev);
        }
    }
}

/* ---- The other windows: one at a time, over whatever screen is up ------------------------------------------------------ */
enum { WIN_NONE, WIN_WARN_CLOCK, WIN_WARN_VMU_TIME, WIN_WARN_BAD_SD, WIN_WARN_NO_SD, WIN_EXIT, WIN_CHEATS, WIN_RECENT_REMOVE,
       WIN_RECENT_CLEAR, WIN_SAVELOAD, WIN_SAVELOAD_DO, WIN_SAVELOAD_SURE, WIN_SAVELOAD_DONE };
#define WIN_MAX_LINES 22

static struct {
    int kind, rows, row, lines;
    const char* title;
    char text[WIN_MAX_LINES][48];
    int8_t line_row[WIN_MAX_LINES];
    int choice[12]; /* what a row does, where the rows differ */
    const gd_item* game;
} win;

static int warn_no_sd, warn_bad_sd; /* what the start has to report (next_warning) */

static int
win_open(void) {
    return win.kind != WIN_NONE;
}

static int
win_lines(void) {
    return win.kind == WIN_NONE ? 0 : win.lines;
}

static const char*
win_line(int index, int* row) {
    *row = win.line_row[index];
    return win.text[index];
}

static void
win_begin(int kind, const char* title) {
    win.kind = kind;
    win.title = title;
    win.rows = win.row = win.lines = 0;
}

static void
win_add(int row, const char* text) {
    if (win.lines < WIN_MAX_LINES) {
        snprintf(win.text[win.lines], sizeof(win.text[0]), "%s", text);
        win.line_row[win.lines++] = (int8_t)row;
    }
}

static void
win_text(const char* text) {
    win_add(-1, text);
}

static void
win_choice(const char* text, int what) {
    if (win.rows < (int)(sizeof(win.choice) / sizeof(win.choice[0]))) {
        win.choice[win.rows] = what;
        win_add(win.rows++, text);
    }
}

static void
draw_win(void) {
    draw_window(win.title, win.lines, win_line, win.row);
}

/* ---- Warnings at start (the wording is 1.7.3's) ---- */
static int
next_warning(void) {
    static const char* const clock_full[] = {"Flashrom's system settings storage", "is full.", "", "Exit to BIOS and set the date/time",
                                             "once to free space.", "", "VMU Clock Sync, Online Clock Sync,",
                                             "and Clock Checkpoint Extender", "will work again.", "", "If you chose not to perform this",
                                             "action, all openMenu clock sync", "features will be non-functional.", NULL};
    static const char* const vmu_time[] = {"No attached VMU could provide a valid", "date and time.", "",
                                           "Use a compatible device, or turn off", "VMU Clock Sync to prevent this",
                                           "message from appearing again.", NULL};
    static const char* const no_sd[] = {"No serial SD card reader was detected.", "", "If you know the reader is connected",
                                        "and the card is okay, power cycle the", "console, or exit to BIOS and select",
                                        "\"Play\" to try again.", NULL};
    static const char* const bad_sd[] = {"The serial SD adapter's card could", "not be read.", "", "It may be corrupt or formatted with",
                                         "an unsupported filesystem (only", "FAT16/32 is supported).", "",
                                         "If you know the card is okay, power", "cycle the console, or exit to BIOS",
                                         "and select \"Play\" to try again.", "", "Close to continue without Serial VMU",
                                         "or saving settings to the SD card.", NULL};
    const char* const* text;
    if (clock_sync_warning_pending()) {
        win_begin(WIN_WARN_CLOCK, "Clock Sync");
        text = clock_full;
    } else if (vmu_time_sync_warning_pending()) {
        win_begin(WIN_WARN_VMU_TIME, "VMU Clock Sync");
        text = vmu_time;
    } else if (warn_bad_sd) {
        win_begin(WIN_WARN_BAD_SD, "Serial SD");
        text = bad_sd;
    } else if (warn_no_sd) {
        win_begin(WIN_WARN_NO_SD, "Serial VMU");
        text = no_sd;
    } else {
        return 0;
    }
    for (int i = 0; text[i]; i++) {
        win_text(text[i]);
    }
    win_text("");
    if (win.kind != WIN_WARN_VMU_TIME) {
        win_choice("Exit to BIOS", 1);
    }
    win_choice("Close", 0);
    sound_sfx(BAUDIO_SFX_ERROR);
    return 1;
}

/* ---- Exit to BIOS and cheats ---- */
enum { EXIT_CLOSE, EXIT_ONLY, EXIT_MOUNT, EXIT_ID, EXIT_ID_MOUNT, EXIT_VMU, EXIT_VMU_MOUNT };

/* What there is to choose for the game (NULL: a folder), as 1.7.3. */
static void
open_exit_menu(const gd_item* g) {
    win_begin(WIN_EXIT, "Exit to BIOS");
    win.game = g;
    if (g) {
        int is_game = g->type[0] && strcmp(g->type, "other") != 0;
        if (is_game && sf_serial_vmu[0] != SERIAL_VMU_OFF) {
            win_choice("Create/Restore Serial VMU", EXIT_VMU_MOUNT);
            win_add(win.rows - 1, "  + Mount disc + Exit to BIOS");
            win_choice("Create/Restore Serial VMU", EXIT_VMU);
            win_add(win.rows - 1, "  + Exit to BIOS");
        } else if (is_game && sf_vm2_send_all[0] != VM2_SEND_OFF && launch_vm2_count() > 0) {
            win_choice("Send game ID + Mount disc + Exit to BIOS", EXIT_ID_MOUNT);
            win_choice("Send game ID + Exit to BIOS", EXIT_ID);
        }
        win_choice("Mount disc + Exit to BIOS", EXIT_MOUNT);
    }
    win_choice("Exit to BIOS", EXIT_ONLY);
    win_choice("Close", EXIT_CLOSE);
    if (g && !strcmp(g->type, "game")) {
        win_text("");
        win_text("Region and VGA patching are not applied");
        win_text("when launching games from the BIOS. Select");
        win_text("\"Disc Image Options\" in GD MENU Card");
        win_text("Manager to patch instead.");
    }
    sound_sfx(BAUDIO_SFX_ENTER);
}

static void
exit_choose(int what) {
    const gd_item* g = win.game;
    switch (what) {
        case EXIT_ONLY: launch_exit_to_bios(NULL, 0, 0); break;
        case EXIT_MOUNT: launch_exit_to_bios(g, 1, 0); break;
        case EXIT_ID: launch_exit_to_bios(g, 0, 1); break;
        case EXIT_ID_MOUNT: launch_exit_to_bios(g, 1, 1); break;
        case EXIT_VMU:
        case EXIT_VMU_MOUNT:
            svmu_mount = what == EXIT_VMU_MOUNT;
            if (svmu_applies(g)) {
                svmu_item = g;
                svmu_begin_restore(g, SVMU_GO_EXIT);
            } else {
                launch_exit_to_bios(g, svmu_mount, 0); /* no serial: nothing to restore */
            }
            break;
        default: break;
    }
}

static void
open_cheats(const gd_item* g) {
    win_begin(WIN_CHEATS, "Use Cheats");
    win.game = g;
    if (g && launch_cheats_available()) {
        win_choice("Launch selected disc with CodeBreaker", 1);
    } else {
        win_text("CodeBreaker not found in");
        win_text("this openMenu build.");
        win_text("");
    }
    win_choice("Close", 0);
    sound_sfx(BAUDIO_SFX_ENTER);
}

static void
start_cheats(const gd_item* g) {
    if (svmu_applies(g)) {
        svmu_item = g;
        svmu_begin_restore(g, SVMU_GO_CHEATS);
        return;
    }
    launch_cheats(g); /* only returns if the launch failed */
    launch_failed();
}

/* ---- The recently played list: take one game off it, or all ---- */
static void
open_recent_confirm(int all) {
    if (history_recent_count() == 0) {
        return;
    }
    win_begin(all ? WIN_RECENT_CLEAR : WIN_RECENT_REMOVE, all ? "Clear List" : "Remove Entry");
    if (all) {
        win_text("Remove all entries from the");
    } else {
        char name[40];
        snprintf(name, sizeof(name), "%.38s", recent_name(recent_row));
        win_text(name);
        win_text("");
        win_text("Remove this entry from the");
    }
    win_text("Recently Played list?");
    win_text("");
    win_choice("Yes", 1);
    win_choice("No", 0);
    sound_sfx(BAUDIO_SFX_ENTER);
}

/* ---- Save/Load: the settings to or from a memory card or the serial SD card ---- */
#define SL_SD 8
enum { SL_CLOSE = 100, SL_SAVE, SL_LOAD, SL_BACK };
static int sl_device;  /* 0..7 a memory card, SL_SD */
static int sl_action;  /* SL_SAVE or SL_LOAD, to be confirmed */
static int sl_changed; /* the settings are other ones now */

/* The state of a place as CRAYON_SF_STATUS_*. */
static int
sl_status(int device) {
    if (device != SL_SD) {
        return savefile_get_device_status((int8_t)device);
    }
    switch (savefile_get_sd_status()) {
        case SD_STATUS_READY: return CRAYON_SF_STATUS_CURRENT_SF;
        case SD_STATUS_OLD: return CRAYON_SF_STATUS_OLD_SF_ROOM;
        case SD_STATUS_FUTURE: return CRAYON_SF_STATUS_FUTURE_SF;
        case SD_STATUS_INVALID: return CRAYON_SF_STATUS_INVALID_SF;
        case SD_STATUS_NO_FILE: return CRAYON_SF_STATUS_NO_SF_ROOM;
        case SD_STATUS_NO_SPACE: return CRAYON_SF_STATUS_NO_SF_FULL;
        default: return CRAYON_SF_STATUS_NO_DEVICE;
    }
}

static unsigned
sl_version(int device) {
    return (unsigned)(device == SL_SD ? savefile_get_sd_version() : savefile_get_device_version((int8_t)device));
}

static void
sl_place(int device, char* out, size_t size) {
    if (device == SL_SD) {
        snprintf(out, size, "Serial SD card");
    } else {
        snprintf(out, size, "Port %c - Socket %d", 'A' + device / 2, device % 2 + 1);
    }
}

static void
open_saveload(void) {
    win_begin(WIN_SAVELOAD, "Save and Load Settings");
    savefile_refresh_device_info();
    if (savefile_sd_available()) {
        savefile_refresh_sd_status();
    }
    for (int d = 0; d <= SL_SD; d++) {
        char line[48], place[24], state[16];
        int status = d == SL_SD && !savefile_sd_available() ? CRAYON_SF_STATUS_NO_DEVICE : sl_status(d);
        int loaded = d == SL_SD ? savefile_was_loaded_from_sd() : (!savefile_was_loaded_from_sd() && savefile_get_startup_device_id() == d);
        sl_place(d, place, sizeof(place));
        switch (status) {
            case CRAYON_SF_STATUS_NO_DEVICE: continue;
            case CRAYON_SF_STATUS_NO_SF_ROOM: snprintf(state, sizeof(state), "(no save)"); break;
            case CRAYON_SF_STATUS_NO_SF_FULL: snprintf(state, sizeof(state), "(full)"); break;
            case CRAYON_SF_STATUS_CURRENT_SF: snprintf(state, sizeof(state), loaded ? "(loaded)" : "(saved)"); break;
            case CRAYON_SF_STATUS_OLD_SF_ROOM:
            case CRAYON_SF_STATUS_OLD_SF_FULL: snprintf(state, sizeof(state), "(old v%u)", sl_version(d)); break;
            case CRAYON_SF_STATUS_FUTURE_SF: snprintf(state, sizeof(state), "(future)"); break;
            default: snprintf(state, sizeof(state), "(invalid)"); break;
        }
        if (d == SL_SD) {
            snprintf(line, sizeof(line), "%s %s", place, state);
        } else {
            snprintf(line, sizeof(line), "%s: %s %s", place, get_vmu_type_name(maple_enum_dev(d / 2, d % 2 + 1)), state);
        }
        win_choice(line, d);
    }
    if (win.rows == 0) {
        win_text("No memory card and no serial SD card.");
    }
    win_text("");
    win_choice("Close", SL_CLOSE);
    sound_sfx(BAUDIO_SFX_ENTER);
}

static void
sl_open_device(int device) {
    static char title[24];
    sl_device = device;
    sl_place(device, title, sizeof(title));
    win_begin(WIN_SAVELOAD_DO, title);
    win_choice("Save to selected", SL_SAVE);
    win_choice("Load from selected", SL_LOAD);
    win_choice("Close", SL_BACK);
    sound_sfx(BAUDIO_SFX_ENTER);
}

static void
sl_result(const char* text) {
    win_begin(WIN_SAVELOAD_DONE, "Save and Load Settings");
    win_text(text);
    win_text("");
    win_choice("Close", 0);
}

static void
sl_run(void) {
    int before = sl_status(sl_device);
    int ok;
    if (sl_action == SL_SAVE) {
        ok = (sl_device == SL_SD ? savefile_save_to_sd() : savefile_save_to_device((int8_t)sl_device)) == 0;
        sound_sfx(ok ? BAUDIO_SFX_CONFIRM : BAUDIO_SFX_ERROR);
        if (ok) {
            uis_snapshot(); /* nothing left to save when Settings is left */
            sl_result("Settings saved successfully.");
        } else if (sl_device != SL_SD && savefile_get_save_size_blocks() > savefile_get_device_free_blocks((int8_t)sl_device)) {
            sl_result("Error: Not enough space on VMU.");
        } else {
            sl_result(sl_device == SL_SD ? "Error: Failed to write to SD." : "Error: Failed to save settings.");
        }
        return;
    }
    ok = (sl_device == SL_SD ? savefile_load_from_sd() : savefile_load_from_device((int8_t)sl_device)) == 0;
    sound_sfx(ok ? BAUDIO_SFX_CONFIRM : BAUDIO_SFX_ERROR);
    if (!ok) {
        sl_result(sl_device == SL_SD ? "Error: Failed to read from SD." : "Error: Failed to load settings.");
        return;
    }
    if (before != CRAYON_SF_STATUS_CURRENT_SF) { /* an old or a newer file: written back in this version's form */
        sl_device == SL_SD ? savefile_save_to_sd() : savefile_save_to_device((int8_t)sl_device);
    }
    uis_check_vmu();
    uis_refresh_devices();
    uis_snapshot();
    sl_changed = 1;
    sl_result(before == CRAYON_SF_STATUS_CURRENT_SF   ? "Settings loaded successfully."
              : before == CRAYON_SF_STATUS_FUTURE_SF ? "Settings loaded and downgraded."
                                                     : "Settings loaded and upgraded.");
}

static void
sl_choose(int action) {
    char line[48];
    int status = sl_status(sl_device);
    int none = status == CRAYON_SF_STATUS_NO_SF_ROOM || status == CRAYON_SF_STATUS_NO_SF_FULL;
    sl_action = action;
    if (status == CRAYON_SF_STATUS_NO_DEVICE) {
        sound_sfx(BAUDIO_SFX_ERROR);
        sl_result(sl_device == SL_SD ? "Error: SD card not detected." : "Error: VMU not detected.");
    } else if (action == SL_SAVE && sl_device != SL_SD && sf_serial_vmu[0] != SERIAL_VMU_OFF) {
        sound_sfx(BAUDIO_SFX_ERROR);
        win_begin(WIN_SAVELOAD_DONE, "Error");
        win_text("When Serial VMU is enabled, openMenu");
        win_text("settings cannot be saved to a VMU.");
        win_text("");
        win_text("Save settings to serial SD card");
        win_text("instead.");
        win_text("");
        win_choice("Close", 0);
    } else if (action == SL_LOAD && none) {
        sound_sfx(BAUDIO_SFX_ERROR);
        sl_result(sl_device == SL_SD ? "Error: No save file on SD." : "Error: No save file on this VMU.");
    } else if (action == SL_LOAD && status == CRAYON_SF_STATUS_INVALID_SF) {
        sound_sfx(BAUDIO_SFX_ERROR);
        sl_result(sl_device == SL_SD ? "Error: SD config file invalid." : "Error: Save file is corrupt.");
    } else if ((action == SL_SAVE && none) || (action == SL_LOAD && status == CRAYON_SF_STATUS_CURRENT_SF)) {
        sl_run();
    } else {
        win_begin(WIN_SAVELOAD_SURE, "Save and Load Settings");
        if (action == SL_SAVE) {
            snprintf(line, sizeof(line), "Overwrite existing save?");
        } else if (status == CRAYON_SF_STATUS_FUTURE_SF) {
            snprintf(line, sizeof(line), "Downgrade future save (v%u)?", sl_version(sl_device));
        } else {
            snprintf(line, sizeof(line), "Load will upgrade old save (v%u).", sl_version(sl_device));
        }
        win_text(line);
        win_text("");
        win_choice("Yes", 1);
        win_choice("No", 0);
        sound_sfx(BAUDIO_SFX_ENTER);
    }
}

/* Loaded settings: the Settings list and the game list follow at once. */
static void
sl_leave(void) {
    win.kind = WIN_NONE;
    if (sl_changed) {
        sl_changed = 0;
        resort_list();
        uis_open_group(page.tab);
        page.count = uis_count();
        if (page.cursor >= page.count) {
            page.cursor = page.top = 0;
        }
    }
}

/* ---- What A and B do in a window ---- */
static void
win_accept(int kind, int what) {
    win.kind = WIN_NONE;
    switch (kind) {
        case WIN_WARN_CLOCK:
        case WIN_WARN_VMU_TIME:
        case WIN_WARN_BAD_SD:
        case WIN_WARN_NO_SD:
            if (kind == WIN_WARN_CLOCK) {
                clock_sync_warning_dismiss();
            } else if (kind == WIN_WARN_VMU_TIME) {
                vmu_time_sync_warning_dismiss();
            } else if (kind == WIN_WARN_BAD_SD) {
                warn_bad_sd = 0;
            } else {
                warn_no_sd = 0;
            }
            if (what) {
                launch_exit_to_bios(NULL, 0, 0);
            }
            break;
        case WIN_EXIT: exit_choose(what); break;
        case WIN_CHEATS:
            if (what) {
                start_cheats(win.game);
            }
            break;
        case WIN_RECENT_REMOVE:
        case WIN_RECENT_CLEAR:
            if (what) {
                kind == WIN_RECENT_CLEAR ? history_recent_clear() : history_recent_remove(recent_row);
                recent_row = recent_row >= history_recent_count() ? history_recent_count() - 1 : recent_row;
                if (history_recent_count() == 0) {
                    recent_row = recent_open = 0;
                }
            }
            break;
        case WIN_SAVELOAD: what == SL_CLOSE ? sl_leave() : sl_open_device(what); break;
        case WIN_SAVELOAD_DO: what == SL_BACK ? open_saveload() : sl_choose(what); break;
        case WIN_SAVELOAD_SURE: what ? sl_run() : open_saveload(); break;
        case WIN_SAVELOAD_DONE: open_saveload(); break;
        default: break;
    }
}

static void
handle_win(button_t b) {
    switch (b) {
        case BTN_UP:
        case BTN_DOWN:
            if (win.rows > 1) {
                win.row = (win.row + (b == BTN_UP ? win.rows - 1 : 1)) % win.rows;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_A:
            if (pointer.clicked && !window_over) {
                break;
            }
            sound_sfx(BAUDIO_SFX_CONFIRM);
            win_accept(win.kind, win.choice[win.row]);
            break;
        case BTN_B:
            sound_sfx(BAUDIO_SFX_CANCEL);
            win_accept(win.kind, win.choice[win.rows - 1]); /* the last row is always "Close" or "No" */
            break;
        default: break;
    }
}

/* The mouse over a window: the choice under it. */
static void
window_hover(float ux, float uy) {
    int row;
    if (svmu_active()) {
        row = window_row_at("Serial VMU", svmu_line_count(), svmu_line, ux, uy);
        if (row >= 0 && svmu_set_row(row)) {
            sound_sfx(BAUDIO_SFX_CURSOR);
        }
        window_over = row >= 0 && row == svmu_row();
    } else {
        row = window_row_at(win.title, win.lines, win_line, ux, uy);
        if (row >= 0 && row != win.row) {
            win.row = row;
            sound_sfx(BAUDIO_SFX_CURSOR);
        }
        window_over = row >= 0;
    }
}

static void
handle_recent(button_t b) {
    int n = popup_count();
    switch (b) {
        case BTN_UP:
            if (recent_row > 0) {
                recent_row--;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_DOWN:
            if (recent_row < n - 1) {
                recent_row++;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_A: {
            const gd_item* g = popup_item(recent_row);
            if (g) {
                sound_sfx(BAUDIO_SFX_ENTER);
                recent_open = 0;
                if (!start_game(g)) { /* only returns if the launch failed */
                    sound_sfx(BAUDIO_SFX_ERROR);
                    show_notice("Could not start the game");
                }
            }
            recent_open = 0;
            break;
        }
        case BTN_Y:
            if (!popup_favorites && popup_item(recent_row)) {
                open_recent_confirm(0);
            } else if (popup_favorites && popup_item(recent_row)) { /* take the game off the favorites */
                favorites_toggle(popup_item(recent_row));
                sound_sfx(BAUDIO_SFX_CONFIRM);
                if (!favorites_save_ok()) {
                    show_notice("Could not save favorites");
                }
                if (favorites_count() == 0) {
                    recent_open = 0;
                } else if (recent_row >= favorites_count()) {
                    recent_row = favorites_count() - 1;
                }
            }
            break;
        case BTN_X:
            if (!popup_favorites) {
                open_recent_confirm(1);
                break;
            }
            /* fall through */
        case BTN_B:
            sound_sfx(BAUDIO_SFX_CANCEL);
            recent_open = 0;
            break;
        default: break;
    }
}

/* The favorites list: the same popup as the recently played one. */
static void
open_favorites(void) {
    popup_favorites = 1;
    if (favorites_count() > 0) {
        recent_open = 1;
        recent_row = 0;
        sound_sfx(BAUDIO_SFX_ENTER);
    } else {
        sound_sfx(BAUDIO_SFX_ERROR);
        show_notice("No favorites yet: X on a game, Favorite");
    }
}

/* The recently played list (a popup over the game list). */
static void
open_recent(void) {
    popup_favorites = 0;
    if (history_recent_count() > 0) {
        recent_open = 1;
        recent_row = 0;
        sound_sfx(BAUDIO_SFX_ENTER);
    } else {
        sound_sfx(BAUDIO_SFX_ERROR);
        show_notice(sf_recently_played[0] == RECENTLY_PLAYED_OFF ? "Recently played is off (Settings)" : "No games played yet");
    }
}

/* ---- Game options popup (X on a game, also from the case viewer): BIOS window with what can be chosen before a game
 * starts. Rows that are planned but not there yet are shown greyed and say so, as the brief asks. */
enum { OPT_START, OPT_DISC, OPT_EMU, OPT_FAVORITE, OPT_INFO, OPT_CHEATS, OPT_EXIT };
#define OPT_MAX 8
static int opt_ids[OPT_MAX];
static int opt_count;

static void
options_build(void) {
    const gd_item* cur = uil_item(uil_cursor());
    opt_count = 0;
    opt_ids[opt_count++] = OPT_START;
    if (cur && uil_disc_total(cur) > 1) {
        opt_ids[opt_count++] = OPT_DISC; /* a multi-disc set in Compact mode */
    }
    if (cur && !strcmp(cur->type, "psx") && launch_bloom_available()) {
        opt_ids[opt_count++] = OPT_EMU; /* PlayStation disc: Bleem! or Bloom */
    }
    opt_ids[opt_count++] = OPT_FAVORITE;
    opt_ids[opt_count++] = OPT_INFO;
    if (cur && !strcmp(cur->type, "game")) {
        opt_ids[opt_count++] = OPT_CHEATS;
    }
    opt_ids[opt_count++] = OPT_EXIT;
    if (options_row >= opt_count) {
        options_row = opt_count - 1;
    }
}

static const char*
options_name(int index) {
    static char disc[32];
    switch (index >= 0 && index < opt_count ? opt_ids[index] : -1) {
        case OPT_START: return "Start game";
        case OPT_DISC:
            snprintf(disc, sizeof(disc), "Disc  < %d of %d >", uil_disc_index() + 1, uil_disc_total(uil_item(uil_cursor())));
            return disc;
        case OPT_EMU: return launch_psx_emulator() ? "Emulator  < Bloom >" : "Emulator  < Bleem! >";
        case OPT_FAVORITE: return favorites_is(uil_item(uil_cursor())) ? "Favorite  < On >" : "Favorite  < Off >";
        case OPT_INFO: return "Game information";
        case OPT_CHEATS: return "Use cheats";
        case OPT_EXIT: return "Exit to BIOS";
        default: return "?";
    }
}

static int
options_dim(int index) {
    int id = index >= 0 && index < opt_count ? opt_ids[index] : -1;
    return id == OPT_CHEATS && !launch_cheats_available();
}

static void
draw_options(void) {
    char title[24];
    const gd_item* cur = uil_item(uil_cursor());
    snprintf(title, sizeof(title), "%.22s", cur ? cur->name : "");
    draw_popup(title, "A: select   B: back", opt_count, options_row, options_name, options_dim);
}

static void
open_options(void) {
    const gd_item* cur = uil_item(uil_cursor());
    if (!cur || uil_is_folder(cur)) {
        open_exit_menu(NULL); /* a folder has nothing else to choose */
        return;
    }
    options_open = 1;
    options_row = 0;
    options_build();
    sound_sfx(BAUDIO_SFX_ENTER);
}

static void open_viewer(void);

/* Starts the game under the cursor (the picked disc of a set); only returns if it could not be started. */
static void
launch_selected(void) {
    const gd_item* game = NULL;
    const gd_item* cur = uil_item(uil_cursor());
    if (cur && !uil_is_folder(cur) && uil_button(BTN_A, &game) == UIL_LAUNCH && game) {
        sound_sfx(BAUDIO_SFX_ENTER);
        if (start_game(game)) {
            return;
        }
    }
    sound_sfx(BAUDIO_SFX_ERROR);
    show_notice("Could not start the game");
}

/* The game under the cursor, of a set the picked disc; NULL on a folder. */
static const gd_item*
selected_disc(void) {
    const gd_item* game = NULL;
    const gd_item* cur = uil_item(uil_cursor());
    return cur && !uil_is_folder(cur) && uil_button(BTN_A, &game) == UIL_LAUNCH ? game : NULL;
}

/* Star or unstar the game under the cursor (the Favorite row of the options popup). */
static void
toggle_favorite(void) {
    int now = favorites_toggle(uil_item(uil_cursor()));
    if (now < 0) {
        sound_sfx(BAUDIO_SFX_ERROR);
        show_notice("The favorites list is full");
        return;
    }
    sound_sfx(BAUDIO_SFX_CONFIRM);
    if (!favorites_save_ok()) {
        show_notice("Could not save favorites");
    }
}

static void
handle_options(button_t b) {
    options_build();
    int id = opt_ids[options_row];
    const gd_item* dummy = NULL;
    switch (b) {
        case BTN_UP:
            if (options_row > 0) {
                options_row--;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_DOWN:
            if (options_row < opt_count - 1) {
                options_row++;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_LEFT:
        case BTN_RIGHT:
            if (id == OPT_DISC) { /* the list's own disc picking (only reached on a set, where Left/Right do not page) */
                sound_sfx(uil_button(b, &dummy) == UIL_REDRAW ? BAUDIO_SFX_CURSOR : BAUDIO_SFX_ERROR);
            } else if (id == OPT_EMU) {
                launch_set_psx_emulator(!launch_psx_emulator());
                sound_sfx(BAUDIO_SFX_CURSOR);
            } else if (id == OPT_FAVORITE) {
                toggle_favorite();
            }
            break;
        case BTN_A:
            switch (id) {
                case OPT_START:
                    options_open = 0;
                    launch_selected();
                    break;
                case OPT_DISC:
                case OPT_EMU: sound_sfx(BAUDIO_SFX_ERROR); break; /* Left/Right pick it */
                case OPT_FAVORITE: toggle_favorite(); break;
                case OPT_INFO:
                    options_open = 0;
                    if (!viewer_open) {
                        open_viewer();
                    } else {
                        sound_sfx(BAUDIO_SFX_CONFIRM);
                    }
                    break;
                case OPT_CHEATS:
                    options_open = 0;
                    open_cheats(selected_disc());
                    break;
                case OPT_EXIT:
                    options_open = 0;
                    open_exit_menu(selected_disc());
                    break;
                default: break;
            }
            break;
        case BTN_B:
        case BTN_X:
            sound_sfx(BAUDIO_SFX_CANCEL);
            options_open = 0;
            break;
        default: break;
    }
}

/* The case of the right panel is under a point (pixels). */
static int
case_at_px(float x, float y) {
    return x >= CARD_X && x <= CARD_X + CARD_W && y >= CARD_Y && y <= CARD_Y + CARD_H;
}

/* The view menu of the list-view button: A does what the five buttons did. */
static void
view_action(int lbtn) {
    blist_press_button(&glist, 0);
    if (lbtn == LBTN_RECENT) {
        viewmenu_choice = lbtn;
        open_recent();
    } else if (lbtn == LBTN_FAVORITES) {
        viewmenu_choice = lbtn;
        open_favorites();
    } else if (lbtn == LBTN_FOLDERS) {
        viewmenu_choice = lbtn;
        go_folders();
    } else if (lbtn == LBTN_SORT) {
        viewmenu_choice = lbtn;
        cycle_sort();
    } else {
        sound_sfx(BAUDIO_SFX_ERROR);
        show_notice("No other groups yet");
    }
}

static void
handle_viewmenu(button_t b) {
    switch (b) {
        case BTN_UP:
            if (viewmenu_row > 0) {
                viewmenu_row--;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_DOWN:
            if (viewmenu_row < 4) {
                viewmenu_row++;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_A:
            viewmenu_open = 0;
            view_action(viewmenu_order[viewmenu_row]);
            break;
        case BTN_B:
            viewmenu_open = 0;
            sound_sfx(BAUDIO_SFX_CANCEL);
            break;
        default: break;
    }
}

static void
handle_games(button_t b) {
    const gd_item* game = NULL;
    if (recent_open) {
        handle_recent(b);
        return;
    }
    if (options_open) {
        handle_options(b);
        return;
    }
    if (viewmenu_open) {
        handle_viewmenu(b);
        return;
    }
    if (viewer_open) {
        handle_viewer(b);
        return;
    }
    if (glist.button >= 0) {
        /* the cursor is on the buttons along the bottom: left of the first is BACK, as in the CD player */
        switch (b) {
            case BTN_LEFT:
                if (glist.button > 0) {
                    glist.button--;
                } else {
                    glist.button = -1;
                    glist.back_selected = 1;
                }
                sound_sfx(BAUDIO_SFX_CURSOR);
                break;
            case BTN_RIGHT:
                if (glist.button < (glist.side ? 0 : BLIST_BUTTONS - 1)) {
                    glist.button++;
                    sound_sfx(BAUDIO_SFX_CURSOR);
                }
                break;
            case BTN_UP:
                glist.button = -1;
                sound_sfx(BAUDIO_SFX_CURSOR);
                break;
            case BTN_B: /* the bottom row is the last level before the main menu */
                glist.button = -1;
                sound_sfx(BAUDIO_SFX_CANCEL);
                bmenu_show_main(&menu, ICON_PLAY);
                screen = SCREEN_MAIN;
                break;
            case BTN_A:
                if (glist.side) { /* the one button: a menu of the five views */
                    viewmenu_open = 1;
                    viewmenu_row = 0;
                    for (int r = 0; r < 5; r++) {
                        viewmenu_row = viewmenu_order[r] == viewmenu_choice ? r : viewmenu_row;
                    }
                    sound_sfx(BAUDIO_SFX_ENTER);
                    break;
                }
                blist_press_button(&glist, glist.button);
                if (glist.button == LBTN_RECENT) {
                    open_recent();
                } else if (glist.button == LBTN_FAVORITES) {
                    open_favorites();
                } else if (glist.button == LBTN_FOLDERS) {
                    go_folders();
                } else if (glist.button == LBTN_SORT) {
                    cycle_sort();
                } else if (glist.button == LBTN_GROUP) {
                    sound_sfx(BAUDIO_SFX_ERROR);
                    show_notice("No other groups yet");
                } else {
                    sound_sfx(BAUDIO_SFX_ERROR);
                }
                break;
            default: break;
        }
        return;
    }
    if (b == BTN_X) { /* the game options popup */
        if (glist.back_selected) {
            sound_sfx(BAUDIO_SFX_ERROR);
        } else {
            open_options();
        }
        return;
    }
    int on_case = b == BTN_A && pointer.clicked && case_at_px(pointer_screen_x(), (float)pointer.y);
    if (b == BTN_Y || on_case) { /* Y, or a click on the case: the case viewer */
        const gd_item* cur = uil_item(uil_cursor());
        if (cur && !uil_is_folder(cur) && (on_case || !glist.back_selected)) {
            open_viewer();
        } else {
            sound_sfx(BAUDIO_SFX_ERROR);
        }
        return;
    }
    if (glist.back_selected) {
        if (b == BTN_RIGHT) { /* along the bottom row to the buttons */
            glist.back_selected = 0;
            glist.button = 0;
            sound_sfx(BAUDIO_SFX_CURSOR);
            return;
        }
        /* the cursor is on the BACK marker below the last row: up goes back to the list, A leaves */
        if (b == BTN_UP) {
            glist.back_selected = 0;
            sound_sfx(BAUDIO_SFX_CURSOR);
            return;
        }
        if (b == BTN_A || b == BTN_B) { /* BACK is on the bottom row: B goes on to the main menu */
            sound_sfx(BAUDIO_SFX_CANCEL);
            glist.back_selected = 0;
            bmenu_show_main(&menu, ICON_PLAY);
            screen = SCREEN_MAIN;
        }
        return;
    } else if (b == BTN_DOWN && uil_count() > 0 && uil_cursor() == uil_count() - 1) {
        glist.back_selected = 1;
        sound_sfx(BAUDIO_SFX_CURSOR);
        return;
    }
    uil_result r = uil_button(b, &game);
    if (r == UIL_LAUNCH) {
        if (!start_game(game)) { /* straight away; only returns if the launch failed */
            sound_sfx(BAUDIO_SFX_ERROR);
            show_notice("Could not start the game");
        }
    } else if (r == UIL_EXIT) {
        /* B at the top folder: first to the bottom row (BACK), a second B leaves; levels are never skipped */
        glist.back_selected = 1;
        sound_sfx(BAUDIO_SFX_CANCEL);
    } else if (r == UIL_RECENT) {
        open_recent();
    } else if (r == UIL_REDRAW) {
        sound_sfx(b == BTN_A ? BAUDIO_SFX_CONFIRM : (b == BTN_B ? BAUDIO_SFX_CANCEL : BAUDIO_SFX_CURSOR));
    }
}

/* The Music screen: the BIOS CD player (cdplayer_cursor_cb). Left / right move, A on a button makes it jump with the
 * confirm sound, A on BACK or B leaves. */
static void
handle_music(button_t b) {
    switch (b) {
        case BTN_LEFT:
            if (bcd_nav(&cdp, BCD_LEFT)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_RIGHT:
            if (bcd_nav(&cdp, BCD_RIGHT)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_A:
            if (cdp.cursor != BCD_BACK) {
                if (bcd_press(&cdp, cdp.cursor)) sound_sfx(BAUDIO_SFX_CONFIRM);
                break;
            }
            /* fall through: A on BACK */
        case BTN_B:
            sound_sfx(BAUDIO_SFX_CANCEL);
            bmenu_show_main(&menu, ICON_MUSIC);
            screen = SCREEN_MAIN;
            break;
        default: break;
    }
}

static void
leave_settings(void) {
    OM_TRACE("OM leave settings: save\n");
    if (uis_commit() != 0) {
        sound_sfx(BAUDIO_SFX_ERROR);
        show_notice("Could not save settings");
    } else {
        sound_sfx(BAUDIO_SFX_CANCEL);
    }
    /* order, multi-disc and recent list changes show up in the list again */
    OM_TRACE("OM leave settings: list\n");
    list_set_folder_root();
    uil_reset();
    OM_TRACE("OM leave settings: labels\n");
    set_icon_labels();
    bmenu_show_main(&menu, ICON_SETTINGS);
    screen = SCREEN_MAIN;
    OM_TRACE("OM leave settings: done\n");
}

static void
enter_datetime(void) {
    int y, mo, d, h, mi;
    clock_get(&y, &mo, &d, &h, &mi);
    saved_page_cursor = page.cursor;
    saved_page_top = page.top;
    bdt_open(&dtedit, &menu, clock_date_order(), y, mo, d, h, mi);
    screen = SCREEN_DATETIME;
}

static void
leave_datetime(void) {
    open_settings(settings_tab);
    page.on_tabs = 0;
    page.cursor = saved_page_cursor;
    page.top = saved_page_top;
}

static void
handle_datetime(button_t b) {
    switch (b) {
        case BTN_LEFT:
            if (bdt_move(&dtedit, -1)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_RIGHT:
            if (bdt_move(&dtedit, 1)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_UP:
            if (bdt_change(&dtedit, 1)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_DOWN:
            if (bdt_change(&dtedit, -1)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_A:
            if (dtedit.cursor == BDT_SELECT) {
                if (clock_set(dtedit.year, dtedit.month, dtedit.day, dtedit.hour, dtedit.minute) == 0) {
                    sound_sfx(BAUDIO_SFX_CONFIRM);
                    update_clock();
                } else {
                    sound_sfx(BAUDIO_SFX_ERROR);
                    show_notice("Could not set the clock");
                }
                leave_datetime();
            } else if (dtedit.cursor == BDT_CANCEL) {
                sound_sfx(BAUDIO_SFX_CANCEL);
                leave_datetime();
            } else {
                bdt_move(&dtedit, 1); /* A on a field moves on to the next one */
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_B:
            sound_sfx(BAUDIO_SFX_CANCEL);
            leave_datetime();
            break;
        default: break;
    }
}

/* ---- Performance test (bench.c): scripted keys, every frame measured, results on the serial port -------------------- */
static void
bench_out(const char* line) {
    serial_log_block("bench", line + (strncmp(line, "OM bench ", 9) ? 0 : 9));
}

static void
bench_begin(void) {
    char info[96];
    if (serial_port_is_open()) { /* the port carries PPP to the DreamPi: the results would go nowhere */
        sound_sfx(BAUDIO_SFX_ERROR);
        show_notice("Hang up first: the serial port is online");
        return;
    }
    show_debug = 0; /* the overlay is not part of what is measured */
    debug_iso = 0;
    bscene_cache_enable(1);
    snprintf(info, sizeof(info), "%s %s games=%d online=%d bios=%s", console_is_pal() ? "PAL" : "NTSC",
             sf_aspect[0] == ASPECT_WIDE ? "16:9" : "4:3", list_all_count(), (int)sf_dcnow[0], g_rom ? g_rom->revision : "?");
    bench_start(2, (unsigned)video_refresh_hz(), info, bench_out);
}

static void
bench_memory(bench_mem* m) {
    struct mallinfo mi = mallinfo();
    m->heap_used = (unsigned)mi.uordblks;
    m->heap_free = (unsigned)mi.fordblks;
    m->arena = (unsigned)mi.arena;
    m->vram_free = (unsigned)pvr_mem_available();
}

static button_t
bench_button(int key) {
    switch (key) {
        case 'U': return BTN_UP;
        case 'D': return BTN_DOWN;
        case 'L': return BTN_LEFT;
        case 'R': return BTN_RIGHT;
        case 'A': return BTN_A;
        case 'B': return BTN_B;
        case 'X': return BTN_X;
        case 'Y': return BTN_Y;
        case 'S': return BTN_START;
        case 'P': return BTN_PAGE_DOWN;
        case 'Q': return BTN_PAGE_UP;
        default: return BTN_NONE;
    }
}

static const char* log_label(void);

/* The start of a step: where the script wants to be. */
static void
bench_apply(const bench_cmd* c) {
    if (c->force_main && screen != SCREEN_MAIN) {
        char line[64];
        snprintf(line, sizeof(line), "forced back to the main menu from %s", log_label());
        serial_log_block("bench", line);
        recent_open = options_open = viewmenu_open = viewer_open = quick_open = quick_t = about_open = credits_open = report_page = vmu_menu_open = 0;
        if (browse_open) {
            close_browse();
        }
        if (screen == SCREEN_SETTINGS || screen == SCREEN_DATETIME) {
            uis_edit_end(0);
            uis_commit();
        }
        bmenu_show_main(&menu, menu.selected);
        screen = SCREEN_MAIN;
    }
    if (c->icon >= 0 && screen == SCREEN_MAIN) {
        bmenu_select(&menu, c->icon);
    }
    if (c->reset_list) {
        games_opened = 1; /* no "remember last game" jump: every run starts at the top */
        list_set_folder_root();
        uil_reset();
    }
}

/* Some rows show or hide others (Serial VMU, the VMU game ID): the list is counted again, the cursor stays on the row it was on. */
static void
recount_rows(int key) {
    if (uis_count() != page.count) {
        int now = uis_find_key(key);
        page.count = uis_count();
        if (now >= 0 && now != page.cursor) {
            page.top += now - page.cursor;
            page.cursor = now;
        }
        if (page.cursor >= page.count) {
            page.cursor = page.count > 0 ? page.count - 1 : 0;
        }
        page.top = page.top > page.count - BPAGE_SLOTS ? page.count - BPAGE_SLOTS : page.top;
        page.top = page.top < 0 ? 0 : page.top;
    }
}

/* The end of a change: kept, or as it was. */
static void
end_edit(int keep) {
    const int key = screen == SCREEN_SETTINGS ? uis_row_key(page.cursor) : 0;
    uis_edit_end(keep);
    if (screen == SCREEN_SETTINGS) {
        recount_rows(key);
    }
}

static void
quick_close(void) {
    end_edit(1);
    quick_open = 0;
    sound_sfx(BAUDIO_SFX_CANCEL);
    if (screen == SCREEN_MAIN) { /* Settings saves when it is left */
        if (uis_commit() != 0) {
            sound_sfx(BAUDIO_SFX_ERROR);
            show_notice("Could not save settings");
        }
        list_set_folder_root(); /* as leave_settings: the order, multi-disc and recent list settings */
        uil_reset();
    }
}

static void
handle_quick(button_t b) {
    switch (b) {
        case BTN_UP:
        case BTN_DOWN:
            if (quick_n > 1) {
                end_edit(1); /* what was changed on the way stays */
                quick_sel = (quick_sel + (b == BTN_UP ? quick_n - 1 : 1)) % quick_n;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_LEFT:
        case BTN_RIGHT:
        case BTN_A:
            if (quick_n && (uis_editing() || uis_edit_begin(quick_rows[quick_sel]))) {
                uis_edit_step(b == BTN_LEFT ? -1 : 1);
                sound_sfx(BAUDIO_SFX_CONFIRM);
            }
            break;
        case BTN_Y:
            if (quick_n) {
                end_edit(1);
                uis_star(quick_rows[quick_sel]);
                quick_n = uis_quick(quick_rows);
                quick_sel = quick_sel < quick_n ? quick_sel : quick_n > 0 ? quick_n - 1 : 0;
                sound_sfx(BAUDIO_SFX_CONFIRM);
            }
            break;
        case BTN_X:
        case BTN_B: quick_close(); break;
        default: break;
    }
}

/* A on a row: its action, or the value lights up to be changed. */
static void
activate_row(int row) {
    switch (uis_action(row)) {
        case UIS_ACTION_DATETIME:
            sound_sfx(BAUDIO_SFX_ENTER);
            enter_datetime();
            break;
        case UIS_ACTION_ABOUT:
            sound_sfx(BAUDIO_SFX_ENTER);
            about_open = 1;
            break;
        case UIS_ACTION_CREDITS:
            sound_sfx(BAUDIO_SFX_ENTER);
            credits_top = 0;
            credits_open = 1;
            break;
        case UIS_ACTION_VMUCLOCK:
            sound_sfx(BAUDIO_SFX_ENTER);
            uis_run(row);
            break;
        case UIS_ACTION_SAVELOAD: open_saveload(); break;
        case UIS_ACTION_BENCH:
            leave_settings();
            bench_begin();
            break;
        default: sound_sfx(uis_edit_begin(row) ? BAUDIO_SFX_ENTER : BAUDIO_SFX_ERROR); break;
    }
}

/* The cursor on the icons: Up / Down open the next tab, Right or A go to its rows, Left to BACK as in the BIOS. */
static void
handle_tabs(button_t b) {
    switch (b) {
        case BTN_UP:
        case BTN_DOWN:
            if (page.back_selected) {
                page.back_selected = 0;
            } else {
                settings_open_tab((page.tab + (b == BTN_UP ? UIS_GROUPS - 1 : 1)) % UIS_GROUPS);
            }
            sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_LEFT:
            if (!page.back_selected) {
                page.back_selected = 1;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_RIGHT:
        case BTN_A:
            if (page.back_selected) {
                if (b == BTN_A) {
                    leave_settings();
                    break;
                }
                page.back_selected = 0;
                sound_sfx(BAUDIO_SFX_CURSOR);
            } else if (page.count > 0) {
                page.on_tabs = 0;
                sound_sfx(BAUDIO_SFX_ENTER);
            }
            break;
        case BTN_X: quick_show(); break;
        case BTN_B: leave_settings(); break;
        default: break;
    }
}

static void
handle_settings(button_t b) {
    int row = page.cursor;
    if (about_open) {
        if (b == BTN_A || b == BTN_B) {
            about_open = 0;
            sound_sfx(BAUDIO_SFX_CANCEL);
        }
        return;
    }
    if (credits_open) {
        if (b == BTN_UP && credits_top > 0) {
            credits_top--;
            sound_sfx(BAUDIO_SFX_CURSOR);
        } else if (b == BTN_DOWN && credits_top < CREDITS_N - CREDITS_ROWS) {
            credits_top++;
            sound_sfx(BAUDIO_SFX_CURSOR);
        } else if (b == BTN_A || b == BTN_B) {
            credits_open = 0;
            sound_sfx(BAUDIO_SFX_CANCEL);
        }
        return;
    }
    if (uis_editing()) {
        switch (b) {
            case BTN_UP:
            case BTN_LEFT: /* the choices in their order: up is the one before, as in a list */
            case BTN_DOWN:
            case BTN_RIGHT:
                uis_edit_step(b == BTN_UP || b == BTN_LEFT ? -1 : 1);
                sound_sfx(BAUDIO_SFX_CURSOR);
                break;
            case BTN_A:
                end_edit(1);
                sound_sfx(BAUDIO_SFX_CONFIRM);
                break;
            case BTN_B:
                end_edit(0);
                sound_sfx(BAUDIO_SFX_CANCEL);
                break;
            default: break;
        }
        return;
    }
    if (page.on_tabs || page.back_selected) {
        handle_tabs(b);
        return;
    }
    switch (b) {
        case BTN_UP:
        case BTN_DOWN: /* the rows wrap, as in the BIOS */
            if (bpage_nav(&page, b == BTN_UP ? BPAGE_UP : BPAGE_DOWN)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        case BTN_RIGHT:
        case BTN_A: activate_row(row); break;
        case BTN_X: quick_show(); break;
        case BTN_Y: {
            const int now = uis_star(row);
            if (now >= 0) {
                sound_sfx(BAUDIO_SFX_CONFIRM);
            } else {
                sound_sfx(BAUDIO_SFX_ERROR);
                show_notice(now == -1 ? "Quick settings are full (6 rows)" : "Only rows with a value can be starred");
            }
            break;
        }
        case BTN_LEFT:
        case BTN_B: /* one level up: the icons */
            page.on_tabs = 1;
            sound_sfx(BAUDIO_SFX_CANCEL);
            break;
        default: break;
    }
}

/* The mouse over a row selects it, as the d-pad would. */
static void
apply_hover(void) {
    float ux = (float)pointer.x, uy = (float)pointer.y;
    if (sf_aspect[0] == ASPECT_WIDE) {
        ux = 320.0f + (ux - 320.0f) / 0.75f;
    }
    if (svmu_active() || win_open()) {
        window_hover(ux, uy);
        return;
    }
    int popup_rows = 0, popup_sel = -1;
    int* popup_cur = NULL;
    if (recent_open) {
        popup_rows = popup_count();
        popup_cur = &recent_row;
    } else if (options_open && screen == SCREEN_GAMES) {
        options_build();
        popup_rows = opt_count;
        popup_cur = &options_row;
    } else if (viewmenu_open && screen == SCREEN_GAMES) {
        popup_rows = 5;
        popup_cur = &viewmenu_row;
    } else if (vmu_menu_open && screen == SCREEN_FILE) {
        popup_rows = VMU_MENU_ROWS;
        popup_cur = &vmu_menu_row;
    } else if (browse_open && screen == SCREEN_FILE) {
        popup_rows = svmu_browse_count() > 0 ? svmu_browse_count() : 0;
        popup_cur = &browse_row;
    }
    if (popup_cur) {
        int sel = *popup_cur;
        int first = sel >= POPUP_ROWS ? sel - POPUP_ROWS + 1 : 0;
        int rows = popup_rows < POPUP_ROWS ? popup_rows : POPUP_ROWS;
        const float rows_y = popup_rows_y(rows);
        if (ux >= POPUP_X && ux <= POPUP_X + POPUP_W && uy >= rows_y && uy < rows_y + (float)rows * GFX_LINE_H) {
            popup_sel = first + (int)((uy - rows_y) / GFX_LINE_H);
            *popup_cur = popup_sel;
        }
        files_over = popup_sel >= 0; /* for the VMU menu: a click outside its rows does nothing */
        return;
    }
    if (quick_open) {
        const int i = (int)((uy - QUICK_TOP) / (GFX_LINE_H + 4.0f));
        if (uy >= QUICK_TOP && i < quick_n && i != quick_sel) {
            end_edit(1);
            quick_sel = i;
            sound_sfx(BAUDIO_SFX_CURSOR);
        }
        return;
    }
    if (about_open || credits_open || uis_editing()) {
        return;
    }
    switch (screen) {
        case SCREEN_MAIN: {
            int i = (uy > 270.0f ? 2 : 0) + (ux >= 320.0f ? 1 : 0);
            if (bmenu_select(&menu, i)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        }
        case SCREEN_GAMES: {
            if (viewer_open) {
                break;
            }
            if (blist_back_at_px_l(&glist, ux, uy)) {
                if (!glist.back_selected) sound_sfx(BAUDIO_SFX_CURSOR);
                glist.back_selected = 1;
                glist.button = -1;
                break;
            }
            {
                int bt = blist_button_at_px_l(&glist, ux, uy);
                if (bt >= 0) {
                    if (bt != glist.button) sound_sfx(BAUDIO_SFX_CURSOR);
                    glist.button = bt;
                    glist.back_selected = 0;
                    break;
                }
            }
            int row = blist_row_in_slot(&glist, blist_slot_at_px(&glist, ux, uy));
            if (row >= 0) {
                glist.back_selected = 0;
                glist.button = -1;
                if (row != uil_cursor()) {
                    uil_set_cursor(row);
                    sound_sfx(BAUDIO_SFX_CURSOR);
                }
            }
            break;
        }
        case SCREEN_FILE: files_over = uif_hover(ux, uy); break;
        case SCREEN_INTERNET: uin_hover(ux, uy); break;
        case SCREEN_RADIO: urd_hover(ux, uy); break;
        case SCREEN_MUSIC: {
            int i = bcd_item_at_px(ux, uy);
            if (i >= 0 && bcd_set_cursor(&cdp, i)) sound_sfx(BAUDIO_SFX_CURSOR);
            break;
        }
        case SCREEN_SETTINGS: {
            if (bpage_back_at_px(ux, uy)) {
                if (!page.back_selected) sound_sfx(BAUDIO_SFX_CURSOR);
                page.back_selected = 1;
                break;
            }
            const int tab = bpage_tab_at_px(&page, ux, uy);
            if (tab >= 0) {
                if (tab != page.tab || !page.on_tabs || page.back_selected) sound_sfx(BAUDIO_SFX_CURSOR);
                page.back_selected = 0;
                page.on_tabs = 1;
                if (tab != page.tab) {
                    settings_open_tab(tab);
                }
                break;
            }
            int row = bpage_row_in_slot(&page, bpage_slot_at_px(&page, ux, uy));
            if (row >= 0) {
                const int came = page.on_tabs;
                page.on_tabs = 0;
                if (bpage_set_cursor(&page, row) || came) sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        }
        default: break;
    }
}

/* A modem connection is torn down in a way that blocks (before a launch): say so on two frames first. */
static void
show_hangup(void) {
    show_notice("Hanging up...");
    for (int i = 0; i < 2; i++) {
        draw_frame();
    }
}

/* What the VMU shows: the main menu's icon the cursor is on, and in a menu that menu's icon, whatever is selected or open there. */
static int
vmu_icon(void) {
    static const uint8_t icon_model[] = {[ICON_PLAY] = 4, [ICON_FILE] = 1, [ICON_MUSIC] = 2, [ICON_SETTINGS] = 3}; /* ROM models */

    switch (screen) {
        case SCREEN_GAMES: return icon_model[ICON_PLAY];
        case SCREEN_FILE:
        case SCREEN_CTRL: return icon_model[ICON_FILE];
        case SCREEN_MUSIC:
        case SCREEN_RADIO: return icon_model[ICON_MUSIC];
        case SCREEN_SETTINGS:
        case SCREEN_DATETIME: return icon_model[ICON_SETTINGS];
        case SCREEN_INTERNET: return BMODEL_GLOBE; /* it has no icon in the main menu */
        case SCREEN_MAIN: break;
    }
    return icon_model[menu.selected & 3];
}

int
ui_bios_run(const bios_rom* rom) {
    g_rom = rom;
    vmu_art_init(rom);
    if (gfx_init(rom) != 0) {
        return -1;
    }
    dbglog_boot("gfx", (unsigned)timer_ms_gettime64());
    /* With the Internet icon: the expansion port (modem, broadband or LAN adapter) is probed now, on its worker, while the start-up
     * loads; it is waited for before the first frame. Probed when the Internet screen first opened, it made that screen stutter for
     * half a second (the modem's resets and self test). */
    dcnow_device_t boot_probe = DCNOW_DEV_NONE;
    const int probe_now = sf_dcnow[0] != DCNOW_OFF;
    if (probe_now) {
        dcnow_detect_device_async(&boot_probe);
    }

    gfx_load_logo("/cd/LOGO.PVR"); /* optional replacement of the Dreamcast logo */
    gfx_load_logo_texts(); /* the letters of the online logos, made from the embedded masks */
    dbglog_boot("logo", (unsigned)timer_ms_gettime64());
    /* game info (players, VMU blocks) comes from META.DAT on the menu disc; db_load_DAT needs it */
    file_t meta_fd = fs_open("/cd/META.DAT", O_RDONLY);
    if (meta_fd != FILEHND_INVALID) {
        fs_close(meta_fd);
        db_load_DAT();
        have_meta = 1;
    }
    case_choices_load("/cd/CASES.INI"); /* the case style and size per game, from the Card Manager */
    dbglog_boot("meta", (unsigned)timer_ms_gettime64());

    sound_init(rom);
    dbglog_boot("sound", (unsigned)timer_ms_gettime64());
    snprintf(status_line, sizeof(status_line), "BIOS %s  %s  boot %08X", rom->revision, sound_status(),
             (unsigned)*(volatile uint32_t*)BOOT_COLOR_ADDR);

    start_color = read_boot_color();
    bmenu_init(&menu, rom, NULL);
    bmenu_show_main(&menu, ICON_PLAY);
    set_icon_labels();
    update_clock();
    online_set_hangup_hook(show_hangup);
    uin_set_meta(have_meta);
    uin_set_launch(start_game); /* games started from the Internet screen restore their Serial VMU first */
    dbglog_boot("menu", (unsigned)timer_ms_gettime64());

    /* Everything the first seconds would otherwise load in the middle of a frame is loaded now, behind the start colour (as the
     * BIOS's gui_init registers all its textures before its first frame): the main menu's models, motions and textures, the tables
     * of the art DATs (else read when the game list first opens), and the Clock extender's one flash write (else in frame 1). */
    vs_set_scene(&menu.scene);
    bmenu_prewarm(&menu, gfx_warm_sink(), 60);
    dbglog_boot("warm", (unsigned)timer_ms_gettime64());
    bmenu_prewarm_screens(&menu, gfx_warm_sink(), page_row, NULL, uis_count()); /* game list, Settings, file grid, CD player */
    dbglog_boot("warm2", (unsigned)timer_ms_gettime64());
    gfx_preload_art_index();
    dbglog_boot("art", (unsigned)timer_ms_gettime64());
    gfx_prewarm_case_pictures();
    fi_prewarm();
    { /* the cases' models: the game list's with their textures (made above), the information screen's geometry only (their spine,
       * back and inner label pictures are made when that screen shows them: making every kind's spine now would keep 160 KB each) */
        static const float still[3] = {0.0f, 0.0f, 0.0f};
        static const bscene_sink none = {NULL, nothing_tri, NULL, NULL};
        for (int id = BMODEL_CASE_WHITE; id < BMODEL_END; id++) {
            if (id != BMODEL_PODIUM) {
                bscene_draw_model(&menu.scene, id, 320.0f, 240.0f, 1.0f, still, bmodel_case_is_list(id) ? gfx_warm_sink() : &none);
            }
        }
    }
    dbglog_boot("cases", (unsigned)timer_ms_gettime64());
    clock_extender_tick();

    for (int i = 0; probe_now && i < 150 && !dcnow_detect_device_async(&boot_probe); i++) {
        thd_sleep(10); /* the probe's end (at most 1.5 s more; it ran while the start-up loaded) */
    }
    dbglog_boot("probe", (unsigned)timer_ms_gettime64());

    /* Cover the first frames (texture uploads) with the start colour so nothing pops in. */
    for (int i = 0; i < 3; i++) {
        gfx_begin_frame(START_COLOR, START_COLOR);
        gfx_end_frame();
    }
    dbglog_boot("frames", (unsigned)timer_ms_gettime64());
    {
        char a[64], b2[64];
        dbglog_boot_lines(a, b2, sizeof(a));
        serial_log_block("boot", a);
        serial_log_block("boot", b2);
    }

    /* Auto-Connect (online_boot) dials on its own thread; it starts in the loop once the screen has faded in (see below), not
     * during the fade: probing the serial port or the modem keeps the CPU busy, and a woken menu thread only gets it back at the
     * next scheduler tick. */
    int online_started = 0;
    warn_no_sd = uis_sd_warning() && !savefile_sd_available() && !savefile_sd_unreadable();
    warn_bad_sd = savefile_sd_unreadable();
    bgm_init();
    svmu_begin_backup(); /* the last game's VMU goes back to the serial SD card, if it left a note */

    uint64_t last_ms = timer_ms_gettime64();
    uint64_t fps_since = last_ms;
    int64_t step_credit_us = 0;
    uint64_t last_us = timer_us_gettime64();
    int frames_this_second = 0;

    uint64_t frame_t0_prev = timer_us_gettime64();
    uint64_t loop_t0 = frame_t0_prev;
    unsigned frame_no = 0;
    dbglog_hitch_info prev_frame = {0}; /* the previous frame's work: its length shows in this frame's period */
    char prev_label[16] = "";
    gfx_stats sec_gs; /* this second's numbers, summed from every frame's */
    memset(&sec_gs, 0, sizeof(sec_gs));

    for (;;) {
        uint64_t logic_t0 = timer_us_gettime64();
        unsigned frame_period = (unsigned)(logic_t0 - frame_t0_prev);
        frame_t0_prev = logic_t0;
        frame_no++;
        if (frame_no > 1 && frame_period > (1500000u / (unsigned)video_refresh_hz())) {
            prev_frame.frame = frame_no - 1;
            prev_frame.ms = (unsigned)((logic_t0 - loop_t0) / 1000u);
            prev_frame.period_us = frame_period;
            dbglog_hitch(&prev_frame, prev_label);
        }
        button_t b = input_poll();
        static int b_trace;
        if (b_trace) {
            OM_TRACE("OM B: frame %u after B ok\n", frame_no);
            b_trace = 0;
        }
        if (bench_active()) {
            bench_cmd bc;
            if (b == BTN_START) {
                bench_stop("stopped by START");
                show_notice("Performance test stopped");
            }
            int key = bench_tick(&bc);
            if (bc.valid) {
                bench_apply(&bc);
            }
            b = bench_active() ? bench_button(key) : BTN_NONE;
            if (!bench_active()) {
                show_notice("Performance test done: results on the serial port");
            }
        }
        if (b == BTN_B) {
            OM_TRACE("OM B: pressed, frame %u, screen %d\n", frame_no, (int)screen);
            b_trace = 1;
        }
        input_mouse(&pointer);
        if (bench_active()) {
            pointer.moved = pointer.clicked = 0; /* the script alone drives the menu */
        }
        if (screen == SCREEN_GAMES && viewer_open && !options_open) {
            viewer_drag(&pointer);
        }
        if (pointer.moved || pointer.clicked) {
            apply_hover(); /* a click acts on what is under the pointer, even if it has not moved */
        }
        int typed = input_typed_char();
        if (!bench_active()) {
            int jx, jy, lt, rt;
            input_analog(&jx, &jy, &lt, &rt);
            const int any = b != BTN_NONE || pointer.moved || pointer.clicked || typed || jx || jy || lt || rt;
            if (ss_step(any)) { /* the input only woke the screen up */
                b = BTN_NONE;
                typed = 0;
                pointer.moved = pointer.clicked = 0;
            }
        }
        if (typed && screen == SCREEN_GAMES && !recent_open && !options_open && !viewmenu_open && !viewer_open && uil_jump_to_letter(typed)) {
            sound_sfx(BAUDIO_SFX_CURSOR);
        }
        if (report_page) {
            handle_report(b);
            b = BTN_NONE;
        }
        if (svmu_active()) {
            handle_svmu(b);
            b = BTN_NONE;
        } else if (win_open()) {
            handle_win(b);
            b = BTN_NONE;
        } else if (fade_step >= FADE_STEPS && next_warning()) {
            b = BTN_NONE;
        }
        if (screen == SCREEN_MAIN && !quick_open && b == BTN_A && pointer.clicked && pointer.y < 62) {
            b = BTN_START; /* a click on the bar pulls it down */
        }
        if (b == BTN_START && screen != SCREEN_INTERNET) { /* the Internet, from everywhere */
            if (fade_step >= FADE_STEPS) {
                if (quick_open) {
                    quick_close();
                    quick_t = 0;
                }
                go_internet();
            }
            b = BTN_NONE;
        }
        if (quick_open) {
            handle_quick(b);
        } else if (screen == SCREEN_MAIN) {
            handle_main(b);
        } else if (screen == SCREEN_GAMES) {
            handle_games(b);
        } else if (screen == SCREEN_DATETIME) {
            handle_datetime(b);
        } else if (screen == SCREEN_FILE) {
            if (b == BTN_A && pointer.clicked && !files_over) {
                b = BTN_NONE; /* a click on nothing does nothing */
            }
            if (browse_open) {
                handle_browse(b);
            } else if (vmu_menu_open) {
                handle_vmu_menu(b);
            } else if (b == BTN_X && uif_grid_slot() >= 0) {
                vmu_menu_slot = uif_grid_slot();
                vmu_menu_row = svmu_slot() == vmu_menu_slot ? 1 : 0;
                vmu_menu_open = 1;
                sound_sfx(BAUDIO_SFX_ENTER);
            } else {
                if (pointer.wheel && uif_pages() && (b == BTN_UP || b == BTN_DOWN)) {
                    b = b == BTN_UP ? BTN_PAGE_UP : BTN_PAGE_DOWN; /* the wheel turns the pages */
                }
                uif_handle(b);
            }
        } else if (screen == SCREEN_MUSIC) {
            handle_music(b);
        } else if (screen == SCREEN_RADIO) {
            const int to = urd_handle(b);
            if (to == URD_LEAVE) {
                bmenu_show_main(&menu, ICON_MUSIC);
                screen = SCREEN_MAIN;
            } else if (to == URD_SAVER) {
                ss_start();
            } else if (to == URD_CD) { /* the first stop of the dial */
                radio_stop();
                bmenu_show_main(&menu, ICON_MUSIC);
                open_cd_player();
            }
        } else if (screen == SCREEN_CTRL) {
            if (uic_handle(b)) { /* left the controller screen: back to the card grid */
                uif_open(&menu);
                uif_set_pal(console_is_pal());
                vmu_menu_open = 0;
                screen = SCREEN_FILE;
            }
        } else if (screen == SCREEN_INTERNET) {
            if (b == BTN_A && pointer.clicked) {
                b = uin_click(pointer_screen_x(), (float)pointer.y, b); /* a click on a popup's button: that button */
            }
            if (!sheet_way && uin_handle(b)) {
                sheet_close();
            }
        } else {
            handle_settings(b);
        }
        if (notice_frames > 0) {
            notice_frames--;
        }
        svmu_tick();
        bgm_tick();
        if (radio_has_sound()) {
            if (uis_radio()) {
                dcnow_status_t conn;
                dcnow_conn_poll(&conn);
                radio_tick(conn.state == DCNOW_CONN_ONLINE);
            } else {
                radio_stop(); /* turned off in the Settings */
            }
        }

        /* Real-time logic steps: as many as the elapsed time asks for. */
        uint64_t now = timer_ms_gettime64();
        /* Logic steps (one per refresh). Counting whole milliseconds made a frame of 16.68 ms count 16 or 17 and so give 0 steps one
         * frame and 2 the next (1% of the frames at 59.94 Hz, 12% at 60.00 Hz): the animation froze for a frame and jumped, a micro
         * stutter. Now a frame that lasted about one refresh (0.7 to 1.3) is exactly one step and carries nothing; a long frame
         * (a hitch, or below 40 fps) is worked out from the microseconds with the remainder carried, as before. */
        int steps;
        {
            const int64_t refresh_us = 1000000 / (int64_t)video_refresh_hz();
            int64_t elapsed_us = (int64_t)(timer_us_gettime64() - last_us);
            last_us += (uint64_t)elapsed_us;
            if (elapsed_us > 100000) {
                elapsed_us = 100000; /* after a stall do not fast-forward */
            }
            if (elapsed_us * 10 >= refresh_us * 7 && elapsed_us * 10 <= refresh_us * 13) {
                steps = 1;
                step_credit_us = 0;
            } else {
                step_credit_us += elapsed_us;
                steps = (int)((step_credit_us + refresh_us / 2) / refresh_us);
                if (steps < 0) {
                    steps = 0;
                }
                step_credit_us -= (int64_t)steps * refresh_us;
            }
            if (steps > MAX_STEPS_PER_FRAME) {
                steps = MAX_STEPS_PER_FRAME;
            }
        }
        for (int i = 0; i < steps; i++) {
            if (screen != SCREEN_INTERNET || sheet_way) { /* under the open sheet nothing of it shows */
                bmenu_update(&menu);
            }
            if (screen == SCREEN_INTERNET) {
                sheet_step();
            }
            quick_t = quick_open ? (quick_t < QUICK_FRAMES ? quick_t + 1 : QUICK_FRAMES) : quick_t > 0 ? quick_t - 1 : 0;
            if (fade_step < FADE_STEPS) {
                fade_step++;
            }
            if (screen == SCREEN_GAMES && viewer_open) {
                viewer_step();
            }
            if (screen == SCREEN_FILE && uif_step()) {
                bmenu_show_main(&menu, ICON_FILE);
                screen = SCREEN_MAIN;
            }
            if (screen == SCREEN_CTRL) {
                uic_step();
            }
        }
        if (screen == SCREEN_FILE) {
            int picked = uif_pad_picked(); /* A on a controller in the top row of the card grid: one hello to its controller unit */
            if (picked) {
                if (uic_open(&menu, picked - 1, console_is_pal())) {
                    uif_set_pad_adapter(picked - 1, uic_adapter_name());
                    screen = SCREEN_CTRL;
                } else {
                    sound_sfx(BAUDIO_SFX_ERROR); /* not a controller the editor knows: the sound alone, no notice line */
                }
            }
        }

        if (screen == SCREEN_MAIN && fade_step >= FADE_STEPS) {
            const bvm_obj* bar = bvm_find(&menu.vm, BMENU_ID_HEADER);
            if (bar) {
                bar_copy = *bar;
                have_bar_copy = 1;
            }
        }
        if (screen == SCREEN_SETTINGS) {
            settings_sync();
        } else if (screen == SCREEN_DATETIME) {
            bdt_sync(&dtedit);
        } else if (screen == SCREEN_FILE) {
            uif_sync();
        } else if (screen == SCREEN_CTRL) {
            uic_sync();
        } else if (screen == SCREEN_MUSIC) {
            bcd_sync(&cdp);
        } else if (screen == SCREEN_INTERNET) {
            if (sheet_way >= 0) {
                uin_sync();
            }
        } else if (screen == SCREEN_RADIO) {
            urd_sync();
        } else if (screen == SCREEN_GAMES) {
            games_sync();
        }

        if (!online_started && fade_step >= FADE_STEPS) {
            online_started = 1;
            online_boot();
        }
        vmu_art_set_model(vmu_icon()); /* sent by vmu_art_tick(), inside online_tick() */
        /* the online engine: a game the DreamPi's phone page asked for starts only on the plain main menu or game list */
        online_tick((screen == SCREEN_MAIN || screen == SCREEN_GAMES) && !recent_open && !quick_open && !about_open && !credits_open &&
                    !viewer_open && !options_open && !viewmenu_open && !svmu_active() && !win_open());
        clock_extender_tick(); /* openMenu 1.7.1's Clock extender: one date write per run when it is on */

        uint64_t logic_end = timer_us_gettime64();
        sync_us_sum += logic_end - logic_t0;
        frames_this_second++;
        if (now - fps_since >= 1000) {
            update_clock();
            gfx_stats gs = sec_gs;
            memset(&sec_gs, 0, sizeof(sec_gs));
            unsigned n = frames_this_second ? (unsigned)frames_this_second : 1u;
            unsigned sync_t = (unsigned)(sync_us_sum / n / 100u);               /* tenths of a millisecond per frame */
            unsigned wait_t = gs.wait_us / n / 100u;
            unsigned total_t = (unsigned)(build_us_sum / n / 100u);
            unsigned build_t = total_t > wait_t ? total_t - wait_t : 0u;       /* drawing without the wait for the PVR */
            snprintf(fps_text, sizeof(fps_text), "%d fps  %u tris", frames_this_second, gfx_triangles());
            snprintf(perf_text[0], sizeof(perf_text[0]), "sync %u.%u build %u.%u wait %u.%u ms", sync_t / 10, sync_t % 10,
                     build_t / 10, build_t % 10, wait_t / 10, wait_t % 10);
            snprintf(perf_text[1], sizeof(perf_text[1]), "gpu %u.%u ta %u.%u ms  %u vtx  hdr %u%s", gs.render_us / n / 1000u,
                     gs.render_us / n / 100u % 10u, gs.ta_us / n / 1000u, gs.ta_us / n / 100u % 10u, gs.vertices / n, gs.headers / n,
                     gfx_autosort() ? " auto" : " pre");
            {
                unsigned beg = (unsigned)(phase_us[0] / n / 100u), bg = (unsigned)(phase_us[1] / n / 100u),
                         all = (unsigned)(phase_us[2] / n / 100u);
                snprintf(perf_text[2], sizeof(perf_text[2]), "begin %u.%u bg %u.%u drawn %u.%u ms", beg / 10, beg % 10, bg / 10,
                         bg % 10, all / 10, all % 10);
                last_sample.beg = beg;
                last_sample.bg = bg;
                last_sample.drawn = all;
                phase_us[0] = phase_us[1] = phase_us[2] = 0;
            }
            if (show_debug && !report_page) {
                dbglog_sample ds = {(unsigned)frames_this_second, gfx_triangles(), sync_t, build_t, wait_t,
                                    gs.render_us / n / 100u, gs.ta_us / n / 100u, gs.vertices / n, gs.headers / n,
                                    (unsigned)gfx_autosort(), last_sample.beg, last_sample.bg, last_sample.drawn};
                dbglog_add(log_label(), &ds);
            }
            sync_us_sum = 0;
            build_us_sum = 0;
            frames_this_second = 0;
            fps_since = now;
        }
        uint64_t draw_t0 = timer_us_gettime64();
        draw_frame(); /* pvr_wait_ready() inside paces this to the display */
        uint64_t draw_t1 = timer_us_gettime64();
        {
            gfx_stats fs;
            gfx_stats_take(&fs);
            sec_gs.wait_us += fs.wait_us;
            sec_gs.render_us += fs.render_us;
            sec_gs.ta_us += fs.ta_us;
            sec_gs.vertices += fs.vertices;
            sec_gs.art_loads += fs.art_loads;
            sec_gs.art_us += fs.art_us;
            sec_gs.text_uploads += fs.text_uploads;
            sec_gs.headers += fs.headers;
            {
                unsigned draw_us = (unsigned)(draw_t1 - draw_t0);
                prev_frame.logic_us = (unsigned)(logic_end - logic_t0);
                prev_frame.build_us = draw_us > fs.wait_us ? draw_us - fs.wait_us : 0;
                prev_frame.wait_us = fs.wait_us;
                prev_frame.art_loads = fs.art_loads;
                prev_frame.art_us = fs.art_us;
                prev_frame.text_uploads = fs.text_uploads;
                snprintf(prev_label, sizeof(prev_label), "%s", log_label());
            }
            if (bench_active()) {
                unsigned draw_us = (unsigned)(draw_t1 - draw_t0);
                bench_frame bf = {frame_period, (unsigned)(logic_end - logic_t0), draw_us > fs.wait_us ? draw_us - fs.wait_us : 0,
                                  fs.wait_us, fs.render_us, fs.ta_us, fs.vertices, fs.headers, gfx_triangles(), fs.art_loads,
                                  fs.art_us, fs.text_uploads};
                bench_mem bm;
                int want = bench_wants_mem();
                if (want) {
                    bench_memory(&bm);
                }
                bench_frame_done(&bf, log_label(), want ? &bm : NULL);
            }
        }
    }
    return 0;
}
