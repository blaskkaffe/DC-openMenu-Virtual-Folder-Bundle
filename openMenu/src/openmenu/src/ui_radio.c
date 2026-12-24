/* ui_radio: see ui_radio.h. */
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kos/fs.h>

#include <bios_audio.h>
#include <bios_cdplayer.h>

#include "backend/dcnow_net.h"
#include "backend/radio.h"
#include "gfx.h"
#include "netprefs.h"
#include "radio_vis.h"
#include "sound.h"
#include "ui_buttons.h"
#include "ui_radio.h"
#include "visuals.h"

#define WHITE 0xFFFFFFFFu
#define YELLOW 0xFFF0E060u
#define GREY 0xFFC8D0E0u
#define TEXT_Z 0.5f
#define PANE_Z 0.4f
#define CHARS 42 /* a line in the panes */

/* the player's panel, over the readouts */
#define TOP_X 52.0f
#define TOP_Y 24.0f
#define TOP_W 536.0f
#define TOP_H 64.0f

/* the list */
#define LIST_X 52.0f
#define LIST_Y 30.0f
#define LIST_W 536.0f
#define LIST_H 307.0f
#define ROWS 9
#define ROW_H 29.0f
#define ROWS_Y (LIST_Y + 40.0f)
#define LIST_HINT_Y 346.0f /* between the list and the player's buttons */

/* the player's four ovals beside the disc */
#define SIDE_L 92.0f
#define SIDE_R 505.0f
#define SIDE_Y 258.0f
#define SIDE_DY 40.0f

/* X: more */
#define MORE_X 130.0f
#define MORE_Y 108.0f
#define MORE_W 380.0f
#define MORE_ROW_H 31.0f
#define MORE_Z 0.7f

#define ID_LIST_BUTTON 0x1305 /* the CD player's repeat button */
#define ID_DISC 0x1200
#define ID_REPEAT 0x1340
#define ID_DIGIT_FIRST 0x1310
#define ID_DIGIT_LAST 0x1319

static bcdplayer cdp;
static bmenu* menu;
static int console_pal;
static char* own; /* RADIO.M3U: stays in memory, the list points into it */
static int list_ready;

static int genre = 1, station; /* what the buttons play */
static int playing;            /* a station was chosen */
static radio_status_t st;
static dcnow_status_t conn;

static int list_open; /* 1 the genres, 2 a genre's stations */
static int list_genre;
static int sel[2], top[2];

static char notice[64];
static int notice_frames;
static unsigned frame;
static int list_icon = -1;

/* the dial: Up goes to it, Left/Right turn it, and the station it rests on for a moment plays (when one is playing: else A starts it). The first stop is the audio CD. */
#define DIAL_CD (-1)
#define DIAL_REST 40 /* frames */
#define DIAL_STEP 196.0f /* pixels from a station to the next */
static int dial_on, dial_at, dial_wait;
static float dial_slide; /* pixels the stations still have to move */

enum { MORE_FULL, MORE_VIS, MORE_AUTO, MORE_AROUND, MORE_VOLUME, MORE_LIST, MORE_SAVER, MORE_ROWS };
static int more_open, more_row;

/* the visualizer over the whole screen */
#define VIS_TEXT 240 /* frames the texts stay after a button or a new song */
static int vis_on, vis_text;
static char vis_title[128];

static void
say(const char* text) {
    snprintf(notice, sizeof(notice), "%s", text);
    notice_frames = 120;
}

/* ---- the list's data ---- */

static void
load_favorites(void) {
    const uint32_t* h;
    int n = np_star_stations(&h);
    rl_set_favorites(h, n);
}

/* Stations of the user's own: RADIO.M3U on the SD card (folder OPENMENU) or on the menu disc. */
static size_t
load_own(void) {
    static const char* const names[] = {"/sd/OPENMENU/RADIO.M3U", "/cd/RADIO.M3U"};
    for (int i = 0; i < 2; i++) {
        file_t f = fs_open(names[i], O_RDONLY);
        if (f == FILEHND_INVALID) {
            continue;
        }
        size_t n = (size_t)fs_total(f);
        n = n > 65536 ? 65536 : n;
        own = malloc(n + 1);
        ssize_t got = own ? fs_read(f, own, n) : -1;
        fs_close(f);
        if (got > 0) {
            own[got] = '\0';
            return (size_t)got;
        }
        free(own);
        own = NULL;
    }
    return 0;
}

static int
rows(void) {
    return list_open == 1 ? rl_genres() : rl_count(list_genre);
}

/* The window of the list around the selected row. */
static void
clamp(void) {
    const int l = list_open - 1, n = rows();
    sel[l] = sel[l] >= n ? n - 1 : sel[l];
    sel[l] = sel[l] < 0 ? 0 : sel[l];
    if (top[l] > sel[l]) {
        top[l] = sel[l];
    }
    if (top[l] < sel[l] - ROWS + 1) {
        top[l] = sel[l] - ROWS + 1;
    }
    top[l] = top[l] > n - ROWS ? n - ROWS : top[l];
    top[l] = top[l] < 0 ? 0 : top[l];
}

/* ---- playing ---- */

static void
start(int g, int i) {
    rl_station s;
    if (rl_get(g, i, &s) != 0) {
        sound_sfx(BAUDIO_SFX_ERROR);
        return;
    }
    genre = g;
    station = i;
    playing = 1;
    dial_at = i;
    dial_wait = 0;
    radio_play(&s);
    dcnow_conn_poll(&conn);
    if (conn.state != DCNOW_CONN_ONLINE && conn.state != DCNOW_CONN_CONNECTING) {
        dcnow_conn_autostart(); /* the station starts when the console is online (radio_tick) */
    }
}

static void
step(int dir) {
    const int n = rl_count(genre);
    if (n > 0) {
        dial_slide = (float)dir * DIAL_STEP;
        start(genre, (station + dir + n) % n);
    }
}

/* The dial by one stop: the CD, then the genre's stations; it ends at both ends. */
static void
turn_dial(int dir) {
    const int to = dial_at + dir;
    if (to < DIAL_CD || to >= rl_count(genre)) {
        sound_sfx(BAUDIO_SFX_ERROR);
        return;
    }
    dial_at = to;
    dial_slide += (float)dir * DIAL_STEP;
    dial_slide = dial_slide > DIAL_STEP * 1.5f ? DIAL_STEP * 1.5f : dial_slide < -DIAL_STEP * 1.5f ? -DIAL_STEP * 1.5f : dial_slide;
    dial_wait = to == DIAL_CD ? 0 : DIAL_REST;
    sound_sfx(BAUDIO_SFX_CURSOR);
}

static void
toggle_star(int g, int i) {
    rl_station s;
    if (rl_get(g, i, &s) != 0) {
        sound_sfx(BAUDIO_SFX_ERROR);
        return;
    }
    const int r = np_station_toggle(rl_hash(s.url));
    sound_sfx(r < 0 ? BAUDIO_SFX_ERROR : BAUDIO_SFX_CONFIRM);
    say(r < 0 ? "Favorites are full (16 stations)" : r ? "Added to Favorites" : "Taken off Favorites");
    load_favorites();
    if (genre == RL_FAVORITES && g == RL_FAVORITES && playing && !r) { /* the list the buttons go through got shorter */
        station = i < station ? station - 1 : station;
        station = station >= rl_count(RL_FAVORITES) ? 0 : station;
    }
}

/* ---- the screen ---- */

/* A list as the fifth button's picture: three lines with a dot, in the black the BIOS's button pictures have. */
static void
make_icon(void) {
    enum { N = 128 };
    if (list_icon >= 0 && gfx_dyn_valid(list_icon)) {
        return;
    }
    unsigned short* px = calloc(N * N, sizeof(*px));
    if (!px) {
        return;
    }
    for (int k = 0; k < 3; k++) {
        const int y0 = 42 + k * 17;
        for (int y = y0; y < y0 + 9; y++) {
            for (int x = 36; x < 92; x++) {
                if (x < 45 || x >= 51) {
                    px[y * N + x] = 0xF112;
                }
            }
        }
    }
    list_icon = gfx_dyn_create(px, N, N);
    free(px);
}

/* The pictures of the five buttons: the Internet screen puts its own on them. */
static void
button_pictures(int on) {
    for (int id = 0x1301; id <= 0x1305; id++) {
        const bvm_obj* o = bvm_find(&menu->vm, (uint16_t)id);
        if (o) {
            gfx_decal_override(o->texlist, on && id == ID_LIST_BUTTON ? list_icon : -1);
        }
    }
}

void
urd_open(bmenu* m, int pal) {
    menu = m;
    console_pal = pal;
    if (!list_ready) {
        const size_t n = load_own();
        list_ready = rl_init(own, n) > 0;
        load_favorites();
        genre = rl_count(RL_FAVORITES) ? RL_FAVORITES : 1;
        list_genre = sel[0] = genre;
    }
    bcd_open(&cdp, m, 1, 0, 0);
    cdp.pal = pal;
    make_icon();
    frame = 0;
    notice_frames = 0;
    list_open = vis_on = more_open = dial_on = dial_wait = 0;
    dial_at = station;
    dial_slide = 0;
    radio_status(&st);
}

/* ---- the visualizer ---- */

static void
vis_begin(void) {
    vis_on = 1;
    vis_text = VIS_TEXT;
}

static void
vis_end(void) {
    vis_on = 0;
    vs_save();
}

int
urd_full_screen(void) {
    return vis_on;
}

static void
vis_sync(void) {
    if (strcmp(vis_title, st.title) != 0) {
        memcpy(vis_title, st.title, sizeof(vis_title));
        vis_text = VIS_TEXT;
    }
    if (vis_text > 0) {
        vis_text--;
    }
}

static int
leave(int how) {
    button_pictures(0);
    return how;
}

static int
handle_list(button_t b) {
    const int l = list_open - 1;
    const int was = sel[l];
    switch (b) {
        case BTN_UP: sel[l] = sel[l] > 0 ? sel[l] - 1 : rows() - 1; break;
        case BTN_DOWN: sel[l] = sel[l] + 1 < rows() ? sel[l] + 1 : 0; break;
        case BTN_PAGE_UP: sel[l] -= ROWS; break;
        case BTN_PAGE_DOWN: sel[l] += ROWS; break;
        case BTN_LEFT:
        case BTN_RIGHT:
            if (list_open == 2) {
                sel[l] = rl_next_letter(list_genre, sel[l], b == BTN_RIGHT ? 1 : -1);
            }
            break;
        case BTN_Y:
            if (list_open == 2) {
                toggle_star(list_genre, sel[l]);
                if (!rows()) {
                    list_open = 1;
                }
                clamp();
            }
            return URD_STAY;
        case BTN_A:
            if (list_open == 1) {
                if (!rl_count(sel[0])) {
                    sound_sfx(BAUDIO_SFX_ERROR);
                    say("Y on a station makes it a favorite");
                    return URD_STAY;
                }
                if (list_genre != sel[0]) {
                    sel[1] = top[1] = 0;
                }
                list_genre = sel[0];
                if (list_genre == genre && playing) {
                    sel[1] = station;
                }
                list_open = 2;
                sound_sfx(BAUDIO_SFX_ENTER);
            } else {
                sound_sfx(BAUDIO_SFX_CONFIRM);
                start(list_genre, sel[1]);
                list_open = 0;
                bcd_set_cursor(&cdp, BCD_PLAY);
                return URD_STAY;
            }
            clamp();
            return URD_STAY;
        case BTN_B:
            sound_sfx(BAUDIO_SFX_CANCEL);
            list_open--;
            if (list_open) {
                clamp();
            }
            return URD_STAY;
        default: return URD_STAY;
    }
    clamp();
    if (sel[l] != was) {
        sound_sfx(BAUDIO_SFX_CURSOR);
    }
    return URD_STAY;
}

static void
volume_step(int by) {
    char text[24];
    const int was = radio_volume();
    radio_set_volume(was + by);
    if (radio_volume() != was) {
        sound_sfx(BAUDIO_SFX_CURSOR);
    }
    snprintf(text, sizeof(text), "Volume %d%%", radio_volume());
    say(text);
}

static void
open_list(void) {
    sound_sfx(BAUDIO_SFX_ENTER);
    notice_frames = 0;
    list_open = 2;
    list_genre = genre;
    sel[0] = genre;
    sel[1] = station;
    if (!rl_count(genre)) {
        list_open = 1;
    }
    clamp();
}

/* Buttons while a visualizer fills the screen: 1 when it was one of its own. */
static int
handle_vis(button_t b, int busy) {
    if (b != BTN_NONE) {
        vis_text = VIS_TEXT;
    }
    switch (b) {
        case BTN_LEFT:
        case BTN_RIGHT:
            sound_sfx(BAUDIO_SFX_CURSOR);
            vs_choose(vs_which() + (b == BTN_LEFT ? -1 : 1));
            return 1;
        case BTN_X:
            sound_sfx(BAUDIO_SFX_CONFIRM);
            vs_set_auto(!vs_auto());
            say(vs_auto() ? "Changes every 40 seconds" : "Stays on this one");
            return 1;
        case BTN_A:
            sound_sfx(BAUDIO_SFX_CONFIRM);
            if (busy) {
                radio_stop();
            } else {
                start(genre, station);
            }
            return 1;
        case BTN_B:
            sound_sfx(BAUDIO_SFX_CANCEL);
            vis_end();
            return 1;
        case BTN_UP: volume_step(10); return 1;
        case BTN_DOWN: volume_step(-10); return 1;
        default: return 0; /* stations, the star and START as on the player */
    }
}

/* 1: the screensaver is wanted */
static int
handle_more(button_t b) {
    switch (b) {
        case BTN_UP: more_row = more_row ? more_row - 1 : MORE_ROWS - 1; break;
        case BTN_DOWN: more_row = more_row + 1 < MORE_ROWS ? more_row + 1 : 0; break;
        case BTN_LEFT:
        case BTN_RIGHT:
        case BTN_A: {
            const int by = b == BTN_LEFT ? -1 : 1;
            if (more_row == MORE_VIS) {
                vs_choose(vs_which() + by);
            } else if (more_row == MORE_AUTO) {
                vs_set_auto(!vs_auto());
            } else if (more_row == MORE_AROUND) { /* what is plugged in, around the blob */
                np_set_around(!np_around());
            } else if (more_row == MORE_VOLUME) {
                radio_set_volume(b == BTN_A && radio_volume() >= 100 ? 10 : radio_volume() + 10 * by);
            } else if (b == BTN_A) {
                more_open = 0;
                vs_save();
                if (more_row == MORE_SAVER) {
                    sound_sfx(BAUDIO_SFX_CONFIRM);
                    return 1;
                }
                if (more_row == MORE_LIST) {
                    open_list();
                } else {
                    sound_sfx(BAUDIO_SFX_ENTER);
                    vis_begin();
                }
                return 0;
            } else {
                return 0;
            }
            break;
        }
        case BTN_X:
        case BTN_B:
            more_open = 0;
            vs_save();
            sound_sfx(BAUDIO_SFX_CANCEL);
            return 0;
        default: return 0;
    }
    sound_sfx(BAUDIO_SFX_CURSOR);
    return 0;
}

int
urd_handle(button_t b) {
    if (b == BTN_START) { /* the Internet, from everywhere */
        if (more_open || vis_on) {
            vs_save();
        }
        more_open = vis_on = list_open = 0;
        sound_sfx(BAUDIO_SFX_ENTER);
        return leave(URD_INTERNET);
    }
    if (list_open) {
        return handle_list(b);
    }
    if (more_open) {
        return handle_more(b) ? URD_SAVER : URD_STAY;
    }
    const int busy = st.state != RADIO_OFF && st.state != RADIO_FAILED;
    if (vis_on && handle_vis(b, busy)) {
        return URD_STAY;
    }
    switch (b) {
        case BTN_LEFT:
        case BTN_RIGHT:
            if (dial_on) {
                turn_dial(b == BTN_LEFT ? -1 : 1);
                break;
            }
            if (bcd_nav(&cdp, b == BTN_LEFT ? BCD_LEFT : BCD_RIGHT)) {
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_UP:
        case BTN_DOWN:
            if (dial_on != (b == BTN_UP)) {
                dial_on = b == BTN_UP;
                sound_sfx(BAUDIO_SFX_CURSOR);
            }
            break;
        case BTN_PAGE_UP:
        case BTN_PAGE_DOWN:
            bcd_press(&cdp, b == BTN_PAGE_UP ? BCD_PREV : BCD_NEXT);
            sound_sfx(BAUDIO_SFX_CONFIRM);
            step(b == BTN_PAGE_UP ? -1 : 1);
            break;
        case BTN_Y: toggle_star(genre, dial_at >= 0 ? dial_at : station); break;
        case BTN_X:
            sound_sfx(BAUDIO_SFX_ENTER);
            more_open = 1;
            break;
        case BTN_B: sound_sfx(BAUDIO_SFX_CANCEL); return leave(URD_LEAVE);
        case BTN_A:
            if (dial_on) {
                sound_sfx(BAUDIO_SFX_CONFIRM);
                if (dial_at == DIAL_CD) {
                    return leave(URD_CD);
                }
                if (busy && dial_at == station) {
                    radio_stop();
                } else {
                    start(genre, dial_at);
                }
                break;
            }
            if (cdp.cursor == BCD_BACK) {
                sound_sfx(BAUDIO_SFX_CANCEL);
                return leave(URD_LEAVE);
            }
            bcd_press(&cdp, cdp.cursor);
            if (cdp.cursor == BCD_REPEAT) {
                open_list();
                break;
            }
            sound_sfx(BAUDIO_SFX_CONFIRM);
            switch (cdp.cursor) {
                case BCD_PREV: step(-1); break;
                case BCD_NEXT: step(1); break;
                case BCD_STOP: radio_stop(); break;
                default:
                    if (busy) {
                        radio_stop();
                    } else {
                        start(genre, station);
                    }
                    break;
            }
            break;
        default: break;
    }
    return URD_STAY;
}

void
urd_hover(float x, float y) {
    if (list_open) {
        const int r = (int)((y - ROWS_Y) / ROW_H);
        if (x >= LIST_X && x < LIST_X + LIST_W && y >= ROWS_Y && r < ROWS && top[list_open - 1] + r < rows()
            && sel[list_open - 1] != top[list_open - 1] + r) {
            sel[list_open - 1] = top[list_open - 1] + r;
            sound_sfx(BAUDIO_SFX_CURSOR);
        }
        return;
    }
    if (vis_on) {
        return;
    }
    if (more_open) {
        const int r = (int)((y - MORE_Y - 42.0f) / MORE_ROW_H);
        if (x >= MORE_X && x < MORE_X + MORE_W && y >= MORE_Y + 42.0f && r < MORE_ROWS && r != more_row) {
            more_row = r;
            sound_sfx(BAUDIO_SFX_CURSOR);
        }
        return;
    }
    const int i = bcd_item_at_px(x, y);
    if (i >= 0) {
        dial_on = 0;
    }
    if (i >= 0 && bcd_set_cursor(&cdp, i)) {
        sound_sfx(BAUDIO_SFX_CURSOR);
    }
}

void
urd_sync(void) {
    radio_status(&st);
    dcnow_conn_poll(&conn);
    frame++;
    if (notice_frames > 0) {
        notice_frames--;
    }
    dial_slide *= 0.82f;
    if (dial_wait > 0 && --dial_wait == 0 && dial_at != station && st.state != RADIO_OFF) { /* stopped: A starts it */
        start(genre, dial_at);
    }
    if (vis_on) {
        vis_sync();
    }
    bcd_set_display(&cdp, BCD_SHOW_PLAYING, playing ? station + 1 : 0, st.seconds);
    bcd_sync(&cdp);
}

/* `text` in at most CHARS characters: a longer one walks through. */
static void
walking_text(const char* text, float x, float y, uint32_t colour) {
    char line[CHARS + 1];
    const int n = (int)strlen(text);
    int at = 0;
    if (n > CHARS) {
        const int way = n - CHARS, t = (int)(frame / 18) % (2 * (way + 8)); /* a rest of 8 steps at both ends */
        at = t < way + 8 ? t : 2 * (way + 8) - t;
        at = at - 4 < 0 ? 0 : at - 4 > way ? way : at - 4;
    }
    snprintf(line, sizeof(line), "%s", text + at);
    gfx_text(line, x, y, TEXT_Z, colour, 1);
}

static const char*
state_text(char* out, size_t size) {
    switch (st.state) {
        case RADIO_WAITING:
            if (conn.state == DCNOW_CONN_FAILED) {
                return conn.count > 1 && conn.lines[1][0] ? conn.lines[1] : "Could not get online";
            }
            return conn.state == DCNOW_CONN_CONNECTING ? "Going online..." : "Waiting for the connection...";
        case RADIO_CONNECTING: return "Calling the station...";
        case RADIO_BUFFERING: snprintf(out, size, "Loading... %d%%", st.buffered > 99 ? 99 : st.buffered); return out;
        case RADIO_FAILED: return st.note;
        case RADIO_PLAYING:
            if (st.title[0]) {
                return st.title;
            }
            snprintf(out, size, "On air");
            return out;
        default: return "Stopped";
    }
}

/* One stop's name at `x` (its middle), at most `chars` long. */
static void
dial_name(const char* name, float x, float y, int chars, uint32_t colour) {
    char line[32];
    const int n = (int)strlen(name);
    snprintf(line, sizeof(line), "%.*s%s", n > chars ? chars - 2 : chars, name, n > chars ? ".." : "");
    const float w = (float)gfx_text_width(line);
    x -= w / 2.0f;
    if (x >= TOP_X + 8.0f && x + w <= TOP_X + TOP_W - 8.0f) {
        gfx_text(line, x, y, TEXT_Z, colour, 1);
    }
}

/* The dial and what plays. */
static void
draw_station(void) {
    char line[160];
    gfx_pane(TOP_X, TOP_Y, TOP_W, TOP_H, PANE_Z, BSCENE_PANE_ARGB);
    if (dial_on) { /* a frame around it: the buttons are the dial's */
        const float x1 = TOP_X + TOP_W, y1 = TOP_Y + TOP_H;
        gfx_rect(TOP_X + 6.0f, TOP_Y, TOP_W - 12.0f, 2.0f, 0.45f, YELLOW);
        gfx_rect(TOP_X + 6.0f, y1 - 2.0f, TOP_W - 12.0f, 2.0f, 0.45f, YELLOW);
        gfx_rect(TOP_X, TOP_Y + 6.0f, 2.0f, TOP_H - 12.0f, 0.45f, YELLOW);
        gfx_rect(x1 - 2.0f, TOP_Y + 6.0f, 2.0f, TOP_H - 12.0f, 0.45f, YELLOW);
    }
    gfx_rect(TOP_X + 8.0f, TOP_Y + 4.0f, TOP_W - 16.0f, 13.0f, 0.45f, 0x60101430u);
    const int first = (int)(-dial_slide / 16.0f), shift = dial_at * 12; /* 12 lines from a station to the next, about */
    for (int i = first - 16; i <= first + 16; i++) {
        const float x = 320.0f + (float)i * 16.0f + dial_slide, d = fabsf(x - 320.0f) * (1.0f / 340.0f);
        const int tall = ((i + shift) & 3) == 0;
        if (d < 0.75f) {
            gfx_rect(x - 1.0f, TOP_Y + (tall ? 5.0f : 10.0f), 2.0f, tall ? 12.0f : 7.0f, 0.455f, (uint32_t)((1.0f - d) * (tall ? 240.0f : 140.0f)) << 24 | 0xFFFFFFu);
        }
    }
    for (int k = -1; k <= 1; k++) {
        rl_station s;
        const int i = dial_at + k;
        const uint32_t c = k ? GREY : YELLOW;
        const float x = 320.0f + (float)k * DIAL_STEP + dial_slide;
        if (i == DIAL_CD) {
            dial_name("Audio CD", x, TOP_Y + 16.0f, 10, c);
        } else if (i >= 0 && rl_get(genre, i, &s) == 0) {
            char starred[RL_NAME + 2];
            snprintf(starred, sizeof(starred), "%s%s", !k && np_station_starred(rl_hash(s.url)) ? "* " : "", s.name);
            dial_name(starred, x, TOP_Y + 16.0f, k ? 11 : 24, c);
        }
    }
    for (int k = 0; k < 6; k++) { /* the pointer */
        gfx_rect(311.0f + (float)k * 1.4f, TOP_Y - 1.0f + (float)k * 3.0f, 18.0f - 2.8f * (float)k, 3.0f, 0.46f, 0xFFFFD433u);
    }
    if (dial_at == DIAL_CD) {
        snprintf(line, sizeof(line), "A opens the CD player");
    } else if (playing && dial_at == station) {
        char what[160];
        snprintf(line, sizeof(line), "%s", state_text(what, sizeof(what)));
    } else {
        char name[RL_NAME];
        snprintf(line, sizeof(line), "%s", rl_genre_name(genre, name, sizeof(name)));
    }
    const int n = (int)strlen(line);
    if (n > CHARS) {
        walking_text(line, TOP_X + 16.0f, TOP_Y + 38.0f, WHITE);
    } else {
        gfx_text(line, 320.0f - (float)gfx_text_width(line) / 2.0f, TOP_Y + 38.0f, TEXT_Z, WHITE, 1);
    }
}

/* What A does now */
static const char*
a_word(void) {
    const int busy = st.state != RADIO_OFF && st.state != RADIO_FAILED;
    if (dial_on) {
        return dial_at == DIAL_CD ? "Open" : busy && dial_at == station ? "Stop" : "Play";
    }
    switch (cdp.cursor) {
        case BCD_BACK: return "Back";
        case BCD_PREV: return "Last";
        case BCD_NEXT: return "Next";
        case BCD_STOP: return "Stop";
        case BCD_REPEAT: return "List";
        default: return busy ? "Stop" : "Play";
    }
}

static void
draw_player(void) {
    char line[80];
    draw_station();
    if (st.state == RADIO_PLAYING && st.kbps) {
        snprintf(line, sizeof(line), "%d kbps", st.kbps);
        gfx_text(line, 578.0f - (float)gfx_text_width(line), 186.0f, TEXT_Z, GREY, 1); /* under TIME */
    }
    if (notice_frames) {
        const float w = (float)gfx_text_width(notice);
        gfx_pane(320.0f - w / 2.0f - 14.0f, 346.0f, w + 28.0f, 30.0f, PANE_Z + 0.05f, 0xD02C3354u);
        gfx_text(notice, 320.0f - w / 2.0f, 349.0f, TEXT_Z, YELLOW, 1);
    }
    ub_button('A', a_word(), SIDE_L, SIDE_Y, TEXT_Z);
    ub_button('X', "More", SIDE_L, SIDE_Y + SIDE_DY, TEXT_Z);
    ub_button('Y', "Star", SIDE_R, SIDE_Y, TEXT_Z);
    ub_button('B', "Back", SIDE_R, SIDE_Y + SIDE_DY, TEXT_Z);
}

/* X: what there is no button for */
static void
draw_more(void) {
    static const char* const names[MORE_ROWS] = {"Full screen", "Visualizer", "Change by itself", "Controllers on blob", "Volume", "Station list", "Screensaver"};
    const float h = 42.0f + (float)MORE_ROWS * MORE_ROW_H + 40.0f;
    char val[48];
    gfx_set_on_top(GFX_TOP_POPUP);
    bscene_draw_panel(&menu->scene, MORE_X - 8.0f, MORE_Y - 8.0f, MORE_W + 16.0f, h + 16.0f, BMENU_ACCENT_MUSIC, gfx_sink());
    gfx_text("More", MORE_X + 14.0f, MORE_Y + 8.0f, MORE_Z, YELLOW, 1);
    for (int r = 0; r < MORE_ROWS; r++) {
        const float y = MORE_Y + 42.0f + (float)r * MORE_ROW_H;
        const uint32_t c = r == more_row ? YELLOW : WHITE;
        if (r == more_row) {
            gfx_rect(MORE_X + 6.0f, y - 2.0f, MORE_W - 12.0f, MORE_ROW_H - 2.0f, MORE_Z - 0.05f, 0x40FFFFFFu);
        }
        val[0] = '\0';
        if (r == MORE_VIS) {
            const char* v = rv_name(vs_which());
            snprintf(val, sizeof(val), "%.17s%s", v, strlen(v) > 17 ? ".." : "");
        } else if (r == MORE_AUTO) {
            snprintf(val, sizeof(val), "%s", vs_auto() ? "On" : "Off");
        } else if (r == MORE_AROUND) {
            snprintf(val, sizeof(val), "%s", np_around() ? "On" : "Off");
        } else if (r == MORE_VOLUME) {
            snprintf(val, sizeof(val), "%d%%", radio_volume());
        }
        gfx_text(names[r], MORE_X + 14.0f, y, MORE_Z, c, 1);
        gfx_text(val, MORE_X + MORE_W - 14.0f - (float)gfx_text_width(val), y, MORE_Z, c, 1);
    }
    static const char keys[] = "A: Choose  B: Close";
    ub_line(keys, 320.0f - ub_line_width(keys) / 2.0f, MORE_Y + h - 34.0f, MORE_Z, WHITE);
    gfx_set_on_top(GFX_TOP_NONE);
}

static void
draw_list(void) {
    const int l = list_open - 1, n = rows();
    char line[80], name[RL_NAME];
    const float x = LIST_X + 16.0f, right = LIST_X + LIST_W - 16.0f;
    gfx_pane(LIST_X, LIST_Y, LIST_W, LIST_H, PANE_Z, BSCENE_PANE_ARGB);
    gfx_text(list_open == 1 ? "Web radio" : rl_genre_name(list_genre, name, sizeof(name)), x, LIST_Y + 8.0f, TEXT_Z, WHITE, 1);
    snprintf(line, sizeof(line), "%d/%d", n ? sel[l] + 1 : 0, n);
    gfx_text(line, right - (float)gfx_text_width(line), LIST_Y + 8.0f, TEXT_Z, GREY, 1);
    for (int r = 0; r < ROWS && top[l] + r < n; r++) {
        const int i = top[l] + r;
        const float y = ROWS_Y + (float)r * ROW_H;
        const uint32_t col = i == sel[l] ? YELLOW : WHITE;
        if (i == sel[l]) {
            gfx_rect(LIST_X + 8.0f, y, LIST_W - 16.0f, ROW_H, 0.45f, 0x40FFFFFFu);
        }
        if (list_open == 1) {
            gfx_text(rl_genre_name(i, name, sizeof(name)), x, y + 2.0f, TEXT_Z, col, 1);
            snprintf(line, sizeof(line), "%d", rl_count(i));
            gfx_text(line, right - 16.0f - (float)gfx_text_width(line), y + 2.0f, TEXT_Z, GREY, 1);
            continue;
        }
        rl_station s;
        if (rl_get(list_genre, i, &s) != 0) {
            continue;
        }
        if (np_station_starred(rl_hash(s.url))) {
            gfx_text("*", x, y + 2.0f, TEXT_Z, YELLOW, 1);
        }
        s.name[playing && list_genre == genre && i == station ? 33 : 42] = '\0';
        gfx_text(s.name, x + 18.0f, y + 2.0f, TEXT_Z, col, 1);
        if (playing && list_genre == genre && i == station && st.state != RADIO_OFF) {
            gfx_text("playing", right - 16.0f - (float)gfx_text_width("playing"), y + 2.0f, TEXT_Z, GREY, 1);
        }
    }
    if (n > ROWS) { /* where in the list this is */
        const float h = (float)ROWS * ROW_H, bar = h * (float)ROWS / (float)n < 12.0f ? 12.0f : h * (float)ROWS / (float)n;
        gfx_rect(right + 4.0f, ROWS_Y, 4.0f, h, 0.45f, 0x30FFFFFFu);
        gfx_rect(right + 4.0f, ROWS_Y + (h - bar) * (float)top[l] / (float)(n - ROWS), 4.0f, bar, 0.46f, 0xC0FFFFFFu);
    }
    if (notice_frames) {
        gfx_text(notice, 320.0f - (float)gfx_text_width(notice) / 2.0f, LIST_HINT_Y, TEXT_Z, YELLOW, 1);
        return;
    }
    const char* keys = list_open == 1 ? "A: Open  B: Back" : "A: Play  Y: Star  B: Genres";
    ub_line(keys, 320.0f - ub_line_width(keys) / 2.0f, LIST_HINT_Y, TEXT_Z, GREY);
}

static void
draw_vis(void) {
    char line[80];
    vs_draw(1, gfx_sink());
    if (list_open) {
        draw_list();
        return;
    }
    if (vis_text || st.state != RADIO_PLAYING) {
        draw_station();
    }
    if (vis_text || notice_frames) {
        const float y = 372.0f;
        gfx_pane(TOP_X, y - 6.0f, TOP_W, 70.0f, PANE_Z, BSCENE_PANE_ARGB);
        gfx_text(notice_frames ? notice : rv_name(vs_which()), TOP_X + 16.0f, y, TEXT_Z, YELLOW, 1);
        snprintf(line, sizeof(line), "%d/%d", vs_which() + 1, rv_count());
        gfx_text(line, TOP_X + TOP_W - 16.0f - (float)gfx_text_width(line), y, TEXT_Z, GREY, 1);
        ub_line(vs_auto() ? "Left/Right: next  X: Stay  Y: Star  B: Back" : "Left/Right: next  X: Change  Y: Star  B: Back", TOP_X + 16.0f, y + 32.0f, TEXT_Z, GREY);
    }
}

void
urd_draw(void) {
    if (vis_on) {
        draw_vis();
        return;
    }
    const bscene_sink* sink = gfx_sink();
    button_pictures(1);
    bmenu_back_style(menu, cdp.cursor == BCD_BACK && !list_open, cdp.anim, console_pal);
    menu->scene.parts = BSCENE_PART_MODEL;
    for (int i = 0; i < menu->vm.count; i++) {
        const bvm_obj* o = &menu->vm.objs[menu->vm.order[i]];
        const int readout = o->id == ID_DISC || (o->id >= ID_DIGIT_FIRST && o->id <= ID_DIGIT_LAST);
        if (o->id == ID_REPEAT || (list_open && readout)) {
            continue; /* the list is where they are */
        }
        bscene_draw_object(&menu->scene, o, sink);
    }
    menu->scene.parts = BSCENE_PART_ALL;
    menu->scene.ovr_n = 0;
    if (list_open) {
        draw_list();
    } else {
        draw_player();
        if (more_open) {
            draw_more();
        }
    }
}
