/* ui_radio: see ui_radio.h. */
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arch/timer.h>
#include <kos/fs.h>

#include <bios_audio.h>
#include <bios_cdplayer.h>
#include <openmenu_savefile.h>

#include "backend/dcnow_net.h"
#include "backend/music_sd.h"
#include "backend/radio.h"
#include "gfx.h"
#include "netprefs.h"
#include "radio_vis.h"
#include "sd_saves.h"
#include "sound.h"
#include "ui_buttons.h"
#include "ui_popup.h"
#include "ui_radio.h"
#include "visuals.h"

#define WHITE 0xFFFFFFFFu
#define YELLOW 0xFFF0E060u
#define GREY 0xFFC8D0E0u
#define TEXT_Z 0.5f
#define PANE_Z 0.4f
#define CHARS 42 /* a line in the display */

/* the player's panel, over the readouts */
#define TOP_X 52.0f
#define TOP_Y 24.0f
#define TOP_W 536.0f
#define TOP_H 80.0f
#define SHOW_X (TOP_X + 13.0f) /* the dark display in the glass */
#define SHOW_Y (TOP_Y + 8.0f)
#define SHOW_W (TOP_W - 26.0f)
#define SHOW_H (TOP_H - 16.0f)

#define MUSIC_DIR "/cd/MUSIC/"

/* the list */
#define LIST_X 52.0f
#define LIST_Y 30.0f
#define LIST_W 536.0f
#define LIST_H 307.0f
#define ROWS 9
#define ROW_H 28.5f
#define ROWS_Y (LIST_Y + 40.0f)
#define LIST_HINT_Y 346.0f /* between the list and the player's buttons */

/* The player's five buttons, left to right, by the BIOS's cursor positions. Its Stop did the same as Play / Pause here and is the list now; the
 * list and Previous change places, so that Play has Previous and Next beside it. */
enum { PB_LIST = BCD_PREV, PB_PREV = BCD_STOP, PB_PLAY = BCD_PLAY, PB_NEXT = BCD_NEXT, PB_MORE = BCD_REPEAT };
#define ID_PREV_BUTTON 0x1301
#define ID_LIST_BUTTON 0x1303 /* the CD player's stop button */
#define ID_MORE_BUTTON 0x1305 /* and its repeat button */

/* X: more */

#define ID_DISC 0x1200
#define ID_REPEAT 0x1340
#define ID_DIGIT_FIRST 0x1310
#define ID_DIGIT_LAST 0x1319

static bcdplayer cdp;
static bmenu* menu;
static int console_pal;
static char* own; /* RADIO.M3U: stays in memory, the list points into it */
static char* songs; /* MUSIC.LST, the same; the songs of the SD card after it */
static int songs_sd; /* there was an SD card when the list was made */
static int list_ready;
static int web = 1; /* the online features are on: the stations are listed too */

static int genre = 1, station; /* what the buttons play */
static int playing;            /* a station was chosen */
static int song_seconds = -1;  /* it is a song this long (0: not known); -1 a station */
#define SHUFFLE_MOST 999
static radio_status_t st;
static dcnow_status_t conn;

static int list_open; /* 1 the genres, 2 a genre's stations */
static int list_genre;
static int sel[2], top[2];

static char notice[64];
static int notice_frames;
static unsigned frame;
static int list_icon = -1, more_icon = -1;

/* the dial: Up goes to it, Left/Right turn it, and the station it rests on for a moment plays (when one is playing: else A starts it). */
#define DIAL_REST 40 /* frames */
#define DIAL_STEP 188.0f /* pixels from a station to the next */
static int dial_on, dial_at, dial_wait;
static float dial_slide; /* pixels the stations still have to move */

static int shuffle; /* the songs of a folder in any order: Previous, Next and what follows a song */

enum { MORE_STAR, MORE_SHUFFLE, MORE_FULL, MORE_VIS, MORE_AUTO, MORE_RINGS, MORE_AROUND, MORE_VOLUME, MORE_SAVER, MORE_ROWS };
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

/* A text file as a whole, NULL when it is not there; *n: its length. */
static char*
load_text(const char* name, size_t most, size_t* n) {
    file_t f = fs_open(name, O_RDONLY);
    if (f == FILEHND_INVALID) {
        return NULL;
    }
    *n = (size_t)fs_total(f);
    *n = *n > most ? most : *n;
    char* text = malloc(*n + 1);
    ssize_t got = text ? fs_read(f, text, *n) : -1;
    fs_close(f);
    if (got <= 0) {
        free(text);
        return NULL;
    }
    text[got] = '\0';
    *n = (size_t)got;
    return text;
}

/* The songs in the menu disc's MUSIC folder (the Card Manager puts them there), and stations of the user's own: RADIO.M3U on the SD card
 * (folder OPENMENU) or on the menu disc. */
static void
load_list(void) {
    size_t n = 0, m = 0;
    songs = load_text(MUSIC_DIR "MUSIC.LST", 256 << 10, &m);
    songs_sd = savefile_sd_available();
    if (songs_sd) { /* and the MP3s of the serial SD card */
        size_t both = 0;
        char* t = msd_list(MSD_ROOT, songs, &both);
        if (t) {
            free(songs);
            songs = t, m = both;
        }
    }
    rl_set_music(songs, m, MUSIC_DIR);
    own = load_text("/sd/OPENMENU/RADIO.M3U", 65536, &n);
    own = own ? own : load_text("/cd/RADIO.M3U", 65536, &n);
    list_ready = rl_init(own, own ? n : 0) > 0;
}

static int
here_is_song(int g, int i) {
    rl_station s;
    return rl_get(g, i, &s) == 0 && rl_is_song(&s);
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
    if (!web && !rl_is_song(&s)) { /* a starred station */
        sound_sfx(BAUDIO_SFX_ERROR);
        say("Online features are off (Settings)");
        return;
    }
    genre = g;
    station = i;
    playing = 1;
    song_seconds = rl_is_song(&s) ? s.seconds : -1;
    dial_at = i;
    dial_wait = 0;
    radio_play(&s);
    if (rl_is_song(&s)) {
        return; /* needs no network */
    }
    dcnow_conn_poll(&conn);
    if (conn.state != DCNOW_CONN_ONLINE && conn.state != DCNOW_CONN_CONNECTING) {
        dcnow_conn_autostart(); /* the station starts when the console is online (radio_tick) */
    }
}

/* The song `dir` places on in the shuffled order of the genre; the order stays until another genre is played. */
static int
shuffled(int dir, int n) {
    static uint16_t order[SHUFFLE_MOST];
    static int order_n, order_genre = -1;
    if (order_n != n || order_genre != genre) {
        for (int i = 0; i < n; i++) {
            order[i] = (uint16_t)i;
        }
        for (int i = n - 1; i > 0; i--) {
            const int k = rand() % (i + 1);
            const uint16_t t = order[i];
            order[i] = order[k];
            order[k] = t;
        }
        order_n = n;
        order_genre = genre;
    }
    for (int i = 0; i < n; i++) {
        if (order[i] == station) {
            return order[(i + dir + n) % n];
        }
    }
    return 0;
}

static void
step(int dir) {
    const int n = rl_count(genre);
    if (n > 0) {
        dial_slide = (float)dir * DIAL_STEP;
        start(genre, shuffle && n <= SHUFFLE_MOST && here_is_song(genre, station) ? shuffled(dir, n) : (station + dir + n) % n);
    }
}

void
urd_tick(int online, int web_allowed) {
    web = web_allowed;
    if (!web && !radio_is_song()) {
        radio_stop(); /* turned off in the Settings */
        return;
    }
    radio_tick(online);
    radio_status_t now;
    radio_status(&now);
    if (now.state == RADIO_ENDED) {
        step(1); /* the next song, whatever screen is open */
        dial_slide = 0;
    }
}

/* The dial by one stop; it ends at both ends. */
static void
turn_dial(int dir) {
    const int to = dial_at + dir;
    if (to < 0 || to >= rl_count(genre)) {
        sound_sfx(BAUDIO_SFX_ERROR);
        return;
    }
    dial_at = to;
    dial_slide += (float)dir * DIAL_STEP;
    dial_slide = dial_slide > DIAL_STEP * 1.5f ? DIAL_STEP * 1.5f : dial_slide < -DIAL_STEP * 1.5f ? -DIAL_STEP * 1.5f : dial_slide;
    dial_wait = DIAL_REST;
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
    say(r < 0 ? "Favorites are full (16)" : r ? "Added to Favorites" : "Taken off Favorites");
    load_favorites();
    if (genre == RL_FAVORITES && g == RL_FAVORITES && playing && !r) { /* the list the buttons go through got shorter */
        station = i < station ? station - 1 : station;
        station = station >= rl_count(RL_FAVORITES) ? 0 : station;
    }
}

/* ---- the screen ---- */

/* The pictures of the list (three lines with a dot) and the options (a cog), in the black the BIOS's button pictures have. */
static int
make_icon(int id, int cog) {
    enum { N = 128 };
    if (id >= 0 && gfx_dyn_valid(id)) {
        return id;
    }
    unsigned short* px = calloc(N * N, sizeof(*px));
    if (!px) {
        return -1;
    }
    for (int y = 0; y < N; y++) {
        for (int x = 28; x < 100; x++) {
            const int k = (y - 42) / 17, row = y >= 42 && k < 3 && (y - 42) % 17 < 9; /* the list's lines */
            const float dx = (float)x - 63.5f, dy = (float)y - 63.5f, d = sqrtf(dx * dx + dy * dy);
            const float rim = cosf(8.0f * atan2f(dy, dx)) > 0.0f ? 36.0f : 27.0f; /* eight teeth */
            if (cog ? d <= rim && d >= 12.0f : row && x >= 36 && x < 92 && (x < 45 || x >= 51)) {
                px[y * N + x] = 0xF112;
            }
        }
    }
    id = gfx_dyn_create(px, N, N);
    free(px);
    return id;
}

/* The pictures of the five buttons: the Internet screen puts its own on them. */
static void
button_pictures(int on) {
    for (int id = 0x1301; id <= 0x1305; id++) {
        const bvm_obj* o = bvm_find(&menu->vm, (uint16_t)id);
        if (o) {
            gfx_decal_override(o->texlist, !on ? -1 : id == ID_LIST_BUTTON ? list_icon : id == ID_MORE_BUTTON ? more_icon : -1);
        }
    }
}

void
urd_open(bmenu* m, int pal, int web_allowed) {
    web = web_allowed;
    rl_set_web(web);
    menu = m;
    console_pal = pal;
    if (list_ready && !playing && songs_sd != savefile_sd_available()) { /* the SD card came or went: a new list */
        list_ready = 0;
        free(songs);
        free(own);
        songs = own = NULL;
    }
    if (!list_ready) {
        load_list();
        srand((unsigned)timer_us_gettime64());
        load_favorites();
        genre = rl_count(RL_FAVORITES) ? RL_FAVORITES : 1;
        list_genre = sel[0] = genre;
    }
    if (genre >= rl_genres()) { /* a station's, and they are off now */
        genre = list_genre = sel[0] = rl_songs() ? 1 : 0;
        station = sel[1] = top[1] = playing = 0;
    }
    bcd_open(&cdp, m, 1, 0, 0);
    cdp.pal = pal;
    list_icon = make_icon(list_icon, 0);
    more_icon = make_icon(more_icon, 1);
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
                    say("Y on a song or station makes it a favorite");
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
        default: return 0; /* stations, the star as on the player */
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
            if (more_row == MORE_STAR) {
                toggle_star(genre, dial_at);
                return 0;
            }
            if (more_row == MORE_SHUFFLE) {
                shuffle = !shuffle;
            } else if (more_row == MORE_VIS) {
                vs_choose(vs_which() + by);
            } else if (more_row == MORE_AUTO) {
                vs_set_auto(!vs_auto());
            } else if (more_row == MORE_RINGS) {
                np_set_rings(!np_rings());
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
                sound_sfx(BAUDIO_SFX_ENTER);
                vis_begin();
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
            bcd_press(&cdp, b == BTN_PAGE_UP ? PB_PREV : PB_NEXT);
            sound_sfx(BAUDIO_SFX_CONFIRM);
            step(b == BTN_PAGE_UP ? -1 : 1);
            break;
        case BTN_Y: toggle_star(genre, dial_at); break;
        case BTN_X:
            sound_sfx(BAUDIO_SFX_ENTER);
            more_open = 1;
            break;
        case BTN_B: sound_sfx(BAUDIO_SFX_CANCEL); return leave(URD_LEAVE);
        case BTN_A:
            if (dial_on) {
                sound_sfx(BAUDIO_SFX_CONFIRM);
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
            if (cdp.cursor == PB_LIST) {
                open_list();
                break;
            }
            if (cdp.cursor == PB_MORE) {
                sound_sfx(BAUDIO_SFX_ENTER);
                more_open = 1;
                break;
            }
            sound_sfx(BAUDIO_SFX_CONFIRM);
            switch (cdp.cursor) {
                case PB_PREV: step(-1); break;
                case PB_NEXT: step(1); break;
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

static up_box
more_box(void) {
    return up_place(UP_WIDE, (float)MORE_ROWS * UP_ROW_H, 1, 240.0f);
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
        const up_box box = more_box();
        const int r = (int)((y - box.rows_y) / UP_ROW_H);
        if (x >= box.x && x < box.x + box.w && y >= box.rows_y && r < MORE_ROWS && r != more_row) {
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
    if (dial_on) { /* the bar is the selected one: no button is lit */
        for (int id = 0x1301; id <= 0x1305; id++) {
            bvm_obj* o = bvm_find(&menu->vm, (uint16_t)id);
            if (o) {
                o->var[0] = 0;
            }
        }
    }
}

/* `text` in at most `chars` characters: a longer one walks through. */
static void
walking_text(const char* text, int chars, float x, float y, uint32_t colour) {
    char line[CHARS + 1];
    const int n = (int)strlen(text);
    int at = 0;
    if (n > chars) {
        const int way = n - chars, t = (int)(frame / 18) % (2 * (way + 8)); /* a rest of 8 steps at both ends */
        at = t < way + 8 ? t : 2 * (way + 8) - t;
        at = at - 4 < 0 ? 0 : at - 4 > way ? way : at - 4;
    }
    snprintf(line, sizeof(line), "%.*s", chars, text + at);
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
            if (song_seconds >= 0) {
                return rl_genre_name(genre, out, size); /* no artist: the folder */
            }
            snprintf(out, size, "On air");
            return out;
        default: return "Stopped";
    }
}

/* One stop's name at `x` (its middle), at most `chars` long, a star before a starred one. */
static void
dial_name(const char* name, int star, float x, float y, int chars, uint32_t colour) {
    char line[32];
    const int n = (int)strlen(name);
    snprintf(line, sizeof(line), "%.*s%s", n > chars ? chars - 2 : chars, name, n > chars ? ".." : "");
    const float w = (float)gfx_text_width(line);
    x -= w / 2.0f;
    if (x >= SHOW_X + 13.0f && x + w <= SHOW_X + SHOW_W - 13.0f) {
        gfx_text(line, x, y, TEXT_Z, colour, 1);
        if (star) {
            up_star(x - 13.0f, y + 12.0f, 8.0f, TEXT_Z);
        }
    }
}

/* The dark display in the glass: ends as oval as the glass's own, a shine on its upper half. */
static void
draw_display(void) {
    enum { N = 16 };
    static const float half[N + 1] = {0.0f, 0.4841f, 0.6614f, 0.7806f, 0.8660f, 0.9270f, 0.9682f, 0.9922f, 1.0f, 0.9922f, 0.9682f, 0.9270f, 0.8660f, 0.7806f, 0.6614f,
                                     0.4841f, 0.0f}; /* a circle's half width, top to bottom */
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    const float rx = SHOW_H * 1.02f; /* as the button's glass: twice as wide as high */
    bscene_vtx v[2 * (N + 1)];
    memset(v, 0, sizeof(v));
    for (int i = 0; i <= N; i++) {
        const float in = rx * (1.0f - half[i]), y = SHOW_Y + SHOW_H * (float)i / (float)N;
        for (int k = 0; k < 2; k++) {
            bscene_vtx* p = &v[2 * i + k];
            p->x = k ? SHOW_X + SHOW_W - in : SHOW_X + in;
            p->y = y;
            p->invw = 0.44f;
            p->argb = 0xB8101C38u;
        }
    }
    gfx_sink()->strip(gfx_sink()->user, v, 2 * (N + 1), none);
    for (int i = 0; i <= N / 2; i++) {
        const uint32_t shine = 0x48u - 0x34u * (uint32_t)i / (N / 2);
        for (int k = 0; k < 2; k++) {
            v[2 * i + k].invw = 0.442f;
            v[2 * i + k].argb = shine << 24 | 0xC8E8FFu;
        }
    }
    gfx_sink()->strip(gfx_sink()->user, v, 2 * (N / 2 + 1), none);
}

/* The dial and what plays. */
static void
draw_station(void) {
    char line[160];
    /* the glass of the player's buttons, drawn out, green as the selected one while the buttons are the dial's; a dark display in it */
    bscene_draw_glass(&menu->scene, TOP_X, TOP_Y, TOP_W, TOP_H, 1.0f, dial_on, 0, 1.0f, gfx_sink());
    draw_display();
    const int first = (int)(-dial_slide / 16.0f), shift = dial_at * 12; /* 12 lines from a station to the next, about */
    for (int i = first - 16; i <= first + 16; i++) {
        const float x = 320.0f + (float)i * 16.0f + dial_slide, d = fabsf(x - 320.0f) * (1.0f / 340.0f);
        const int tall = ((i + shift) & 3) == 0;
        if (d < 0.7f) {
            gfx_rect(x - 1.0f, SHOW_Y + (tall ? 0.0f : 5.0f), 2.0f, tall ? 12.0f : 7.0f, 0.455f, (uint32_t)((1.0f - d) * (tall ? 240.0f : 140.0f)) << 24 | 0xFFFFFFu);
        }
    }
    for (int k = -1; k <= 1; k++) {
        rl_station s;
        const int i = dial_at + k;
        const uint32_t c = k ? GREY : YELLOW;
        const float x = 320.0f + (float)k * DIAL_STEP + dial_slide;
        if (i >= 0 && rl_get(genre, i, &s) == 0) {
            dial_name(s.name, !k && np_station_starred(rl_hash(s.url)), x, SHOW_Y + 12.0f, k ? 10 : 22, c);
        }
    }
    for (int k = 0; k < 6; k++) { /* the pointer */
        gfx_rect(311.0f + (float)k * 1.4f, SHOW_Y - 5.0f + (float)k * 3.0f, 18.0f - 2.8f * (float)k, 3.0f, 0.46f, 0xFFFFD433u);
    }
    if (!rl_count(genre)) {
        snprintf(line, sizeof(line), "No music yet: MP3s go in the MUSIC folder");
    } else if (playing && dial_at == station) {
        char what[160];
        snprintf(line, sizeof(line), "%s", state_text(what, sizeof(what)));
    } else {
        char name[RL_NAME];
        snprintf(line, sizeof(line), "%s", rl_genre_name(genre, name, sizeof(name)));
    }
    float right = 534.0f;
    rl_station s;
    if (rl_get(genre, dial_at, &s) == 0) { /* how to star it: the star itself stands before the name */
        const char* word = np_station_starred(rl_hash(s.url)) ? "Y: Unstar" : "Y: Star";
        right -= ub_line_width(word);
        ub_line(word, right, SHOW_Y + 36.0f, TEXT_Z, GREY);
        right -= 14.0f;
    }
    if (playing && dial_at == station && st.state == RADIO_PLAYING && song_seconds > 0) { /* how far the song is */
        const float all = 408.0f, done = all * (float)(st.seconds < song_seconds ? st.seconds : song_seconds) / (float)song_seconds;
        gfx_rect(320.0f - all / 2.0f, SHOW_Y + SHOW_H - 2.0f, all, 2.0f, 0.455f, 0x50FFFFFFu);
        gfx_rect(320.0f - all / 2.0f, SHOW_Y + SHOW_H - 2.0f, done, 2.0f, 0.46f, 0xFFFFD433u);
    }
    const float w = (float)gfx_text_width(line);
    if (w > right - 106.0f) {
        const int fit = (int)((right - 106.0f) / 10.2f);
        walking_text(line, fit > CHARS ? CHARS : fit, 106.0f, SHOW_Y + 36.0f, WHITE);
    } else { /* in the middle, or as near to it as the time lets it */
        gfx_text(line, 320.0f + w / 2.0f > right ? right - w : 320.0f - w / 2.0f, SHOW_Y + 36.0f, TEXT_Z, WHITE, 1);
    }
}

static void
draw_player(void) {
    draw_station();
    if (!dial_on && !notice_frames && (cdp.cursor == PB_LIST || cdp.cursor == PB_MORE)) { /* the two whose picture is not on every player */
        const char* name = cdp.cursor == PB_LIST ? "List" : "Options";
        float x, y;
        bcd_item_px(cdp.cursor, &x, &y);
        gfx_text(name, x - (float)gfx_text_width(name) / 2.0f, y - 48.0f, TEXT_Z, WHITE, 1);
    }
    if (notice_frames) {
        const float w = (float)gfx_text_width(notice);
        gfx_plate(320.0f - w / 2.0f - 14.0f, 344.0f, w + 28.0f, 34.0f, PANE_Z + 0.05f, 0xE02B2A47u);
        gfx_text(notice, 320.0f - w / 2.0f, 349.0f, TEXT_Z, YELLOW, 1);
    }
}

/* X: what there is no button for */
static void
draw_more(void) {
    static const char* const names[MORE_ROWS] = {"Favorite", "Shuffle songs", "Full screen", "Visualizer", "Change by itself", "Sound rings on water", "Controllers on blob", "Volume", "Screensaver"};
    const up_box b = more_box();
    char volume[8];
    rl_station here;
    const int starred = rl_get(genre, dial_at, &here) == 0 && np_station_starred(rl_hash(here.url));
    snprintf(volume, sizeof(volume), "%d%%", radio_volume());
    gfx_set_on_top(GFX_TOP_POPUP);
    up_frame(&menu->scene, &b, BMENU_ACCENT_MUSIC, "Options", NULL, "A: Choose  B: Back");
    for (int r = 0; r < MORE_ROWS; r++) {
        const char* v = r == MORE_STAR     ? (starred ? "Yes" : "No")
                        : r == MORE_SHUFFLE ? (shuffle ? "On" : "Off")
                        : r == MORE_VIS    ? rv_name(vs_which())
                        : r == MORE_AUTO   ? (vs_auto() ? "On" : "Off")
                        : r == MORE_RINGS  ? (np_rings() ? "On" : "Off")
                        : r == MORE_AROUND ? (np_around() ? "On" : "Off")
                        : r == MORE_VOLUME ? volume
                                           : NULL;
        up_row(&b, b.rows_y + (float)r * UP_ROW_H, names[r], v, (r == more_row ? UP_ON : 0) | UP_STEP);
    }
    gfx_set_on_top(GFX_TOP_NONE);
}

static void
draw_list(void) {
    const int l = list_open - 1, n = rows();
    char line[80], name[RL_NAME];
    const float x = LIST_X + 16.0f, right = LIST_X + LIST_W - 16.0f;
    gfx_plate(LIST_X, LIST_Y, LIST_W, LIST_H, PANE_Z, GFX_PLATE_ARGB);
    snprintf(line, sizeof(line), "%d/%d", n ? sel[l] + 1 : 0, n);
    up_title(x, LIST_Y + 7.0f, LIST_W - 32.0f, list_open == 1 ? (web ? "Music and web radio" : "Music") : rl_genre_name(list_genre, name, sizeof(name)), line, UP_PAGE_Z);
    for (int r = 0; r < ROWS && top[l] + r < n; r++) {
        const int i = top[l] + r;
        const float y = ROWS_Y + (float)r * ROW_H;
        const uint32_t col = i == sel[l] ? UP_INK : UP_SOFT, side = i == sel[l] ? UP_INK : GREY;
        if (i == sel[l]) {
            up_pick(LIST_X + 8.0f, y, LIST_W - 28.0f, ROW_H);
        }
        if (list_open == 1) {
            gfx_text(rl_genre_name(i, name, sizeof(name)), x, y + 2.0f, TEXT_Z, col, 1);
            snprintf(line, sizeof(line), "%d", rl_count(i));
            gfx_text(line, right - 16.0f - (float)gfx_text_width(line), y + 2.0f, TEXT_Z, side, 1);
            continue;
        }
        rl_station s;
        if (rl_get(list_genre, i, &s) != 0) {
            continue;
        }
        if (np_station_starred(rl_hash(s.url))) {
            up_star(x + 6.0f, y + ROW_H * 0.5f, 7.0f, TEXT_Z);
        }
        const int here = playing && list_genre == genre && i == station && st.state != RADIO_OFF;
        if (!here && s.by[0]) { /* the artist at the right */
            s.by[18] = '\0';
            gfx_text(s.by, right - 16.0f - (float)gfx_text_width(s.by), y + 2.0f, TEXT_Z, side, 1);
        }
        s.name[here ? 33 : s.by[0] ? 26 : 42] = '\0';
        gfx_text(s.name, x + 18.0f, y + 2.0f, TEXT_Z, col, 1);
        if (here) {
            gfx_text("playing", right - 16.0f - (float)gfx_text_width("playing"), y + 2.0f, TEXT_Z, side, 1);
        }
    }
    up_scroll_at(right + 5.0f, ROWS_Y, (float)ROWS * ROW_H, top[l], ROWS, n, UP_PAGE_Z - 0.05f);
    if (notice_frames) {
        gfx_text(notice, 320.0f - (float)gfx_text_width(notice) / 2.0f, LIST_HINT_Y, TEXT_Z, YELLOW, 1);
        return;
    }
    const char* keys = list_open == 1 ? "A: Open  B: Back" : "A: Play  Y: Star  B: Back";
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
        gfx_plate(TOP_X, y - 6.0f, TOP_W, 70.0f, PANE_Z, GFX_PLATE_ARGB);
        gfx_text(notice_frames ? notice : rv_name(vs_which()), TOP_X + 16.0f, y, TEXT_Z, WHITE, 1);
        snprintf(line, sizeof(line), "%d/%d", vs_which() + 1, rv_count());
        gfx_text(line, TOP_X + TOP_W - 16.0f - (float)gfx_text_width(line), y, TEXT_Z, GREY, 1);
        ub_line(vs_auto() ? "Left/Right: Next  X: Stay  B: Back" : "Left/Right: Next  X: Change  B: Back", TOP_X + 16.0f, y + 32.0f, TEXT_Z, GREY);
    }
}

/* The CD in the middle: not while music plays and the visualizer has its blob there (the owner may not want it at all any more: DISC_NEVER 1 then).
 * It gets small and goes, and comes back the same way. */
#define DISC_NEVER 0
static float disc_in = 1.0f;

static void
draw_disc(const bvm_obj* o, const bscene_sink* sink) {
    const int gone = DISC_NEVER || (playing && rv_is_blob(vs_which()));
    disc_in += gone ? -1.0f / 24.0f : 1.0f / 24.0f;
    disc_in = disc_in < 0.0f ? 0.0f : disc_in > 1.0f ? 1.0f : disc_in;
    if (disc_in > 0.0f) {
        bvm_obj d = *o;
        if (disc_in < 1.0f) {
            d.model_scale = (o->model_scale > 0.0f ? o->model_scale : 1.0f) * disc_in * disc_in * (3.0f - 2.0f * disc_in);
        }
        bscene_draw_object(&menu->scene, &d, sink);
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
        if (o->id == ID_REPEAT || (o->id >= ID_DIGIT_FIRST && o->id <= ID_DIGIT_LAST) || (list_open && o->id == ID_DISC)) {
            continue; /* the time is in the display, the list is where the disc is */
        }
        if (o->id == ID_LIST_BUTTON || o->id == ID_PREV_BUTTON) { /* each with the other one's picture */
            const bvm_obj* other = bvm_find(&menu->vm, o->id == ID_LIST_BUTTON ? ID_PREV_BUTTON : ID_LIST_BUTTON);
            bvm_obj b = *o;
            if (other) {
                b.model = other->model;
                b.texlist = other->texlist;
            }
            bscene_draw_object(&menu->scene, &b, sink);
            continue;
        }
        if (o->id == ID_DISC) {
            draw_disc(o, sink);
            continue;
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
