/*
 * bios_filescr: the BIOS File screen (memory cards), ported from the boot ROM: file_screen_update 0x8C017A60 and
 * what it calls -- the card grid (vmu_card_select_grid 0x8C01F742), the file browser (vmu_file_browser_update
 * 0x8C01D5D8, vmu_info_panel 0x8C01E556, vmu_file_info_draw 0x8C01EB7C), the popup lists (popup_list_choose
 * 0x8C010DB0), the message boxes (message_box 0x8C011560), the copy box (vmu_progress_dialog 0x8C020340) and the
 * card zoom (file_zoom_card_anim 0x8C018B20). Same objects, scripts, ids, positions, text surfaces, cursor tables
 * and state machines as the original.
 *
 * The memory cards themselves are the caller's: it fills bfs_card (what the BIOS keeps in g_vmu) and carries
 * out the copies, deletions and memory resets the screen asks for (bfs_op). Portable C.
 */
#ifndef BIOS_FILESCR_H
#define BIOS_FILESCR_H

#include "bios_menu.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The card after the sockets: something on an SD card that the app shows as a memory card (an image of one, a folder of saves). It is not on
 * the card grid: bfs_open_sd() opens it. As a destination of a copy it is the SD card itself (bfs.sd). */
#define BFS_SD 8
#define BFS_CARDS 9
#define BFS_SLOTS 8      /* slot = port * 2 + socket - 1: A1 A2 B1 B2 C1 C2 D1 D2 */
#define BFS_MAX_FILES 200

/* card status, as the BIOS keeps it (g_vmu + slot * 0x1E674 + 0x7F8) */
#define BFS_CARD_NONE 0
#define BFS_CARD_ERROR 2      /* removed, or it cannot be read */
#define BFS_CARD_READY 3
#define BFS_CARD_UNFORMATTED 4
#define BFS_CARD_READING 5    /* the files are being read: the card shows the VMU's busy animation */

typedef struct bfs_file {
    char name[13];   /* directory name */
    char vmdesc[17]; /* VMS header 0x00: the description shown on the VMU */
    char desc[33];   /* VMS header 0x10: the description for the boot ROM file manager */
    char app[17];    /* VMS header 0x30: the application that made the file (files are sorted by it) */
    int blocks;
    uint8_t time[8]; /* directory time stamp, BCD: century, year, month, day, hour, minute, second, weekday */
    uint8_t protect; /* 0xFF: copy protected */
    uint8_t game;    /* a VMU game (file type 0xCC) */
    uint8_t header;  /* 2 once the VMS header (and icon) has been read; the tile shows no icon before */
    uint8_t icons;   /* icon frames (0..3) */
    uint8_t eyecatch;/* eyecatch type 0..3 */
    uint8_t frame;   /* the icon frame shown (animated by the screen) */
    int16_t speed;   /* frames per icon frame */
    int16_t wait;
    uint16_t palette[16];    /* ARGB4444 */
    const uint8_t* bitmaps;  /* icons * 512 bytes, 32x32 at 4 bits a pixel; the caller's memory */
} bfs_file;

typedef struct bfs_card {
    int status;          /* BFS_CARD_* */
    uint32_t colour;     /* ARGB of the card's body: the custom colour of the root block, 0xFFFFFFFF none */
    uint16_t icon[32 * 32]; /* the card's own picture (ICONDATA_VMS) as ARGB4444, see bfs_mono_icon() */
    int free_blocks, total_blocks;
    int nfiles;
    bfs_file* files;     /* the caller's array of BFS_MAX_FILES */
    uint32_t serial;     /* bump when anything above changes (the screen redraws what shows the card) */
} bfs_card;

/* The picture of a monochrome 32x32 VMU icon as the BIOS shows it (vmu_icon_to_texture 0x8C0220C0): set pixels
 * `fg` (0xF225 normally, 0xFD00 for an unformatted card), the others 0xFBC6. */
void bfs_mono_icon(const uint8_t bits[128], uint16_t fg, uint16_t out[32 * 32]);

/* A microphone or rumble pack that does something */
typedef struct bfs_slot_fx {
    int on;
    float shake; /* 0..1: it shivers in its slot */
    float size;  /* of the whole thing, 1 normal */
    float ball;  /* of the microphone's green top, 1 normal */
} bfs_slot_fx;

/* What the screen asks the caller to do */
#define BFS_OP_NONE 0
#define BFS_OP_COPY 1    /* files[] of card src to card dst, overwriting files of the same name */
#define BFS_OP_DELETE 2  /* files[] of card src */
#define BFS_OP_FORMAT 3  /* memory reset of card src with icon `shape` and colour `colour` (0xAARRGGBB, 0 = none) */
#define BFS_OP_LOOK 4    /* change only the icon `shape` and colour `colour` of card src: no file is touched */
#define BFS_OP_UNPROTECT 6 /* files[] of card src lose their copy protection */
#define BFS_OP_EXTEND 5  /* card src uses all of its memory: the blocks the BIOS leaves unused become free space */

typedef struct bfs_op {
    int kind;
    int src, dst;
    int files[BFS_MAX_FILES]; /* indices into the card's files */
    int nfiles;
    int force;    /* COPY: protected files too */
    int shape;
    uint32_t colour;
    /* the caller: */
    int current;  /* the file being copied (index into files[]), for its name in the copy box */
    int progress; /* 0..1000 */
    int done;     /* set when finished; the cards' data must be up to date by then */
    int failed;
} bfs_op;

typedef struct bfs_host {
    void* user;
    void (*sfx)(void* user, int id); /* ui_sfx: BAUDIO_SFX_* numbers */
    /* The eyecatch of a file as 72x56 ARGB4444. Returns 0 if there is one, > 0 if it is still being read (asked again when the
     card's serial changes), < 0 if there is none. May be NULL. */
    int (*eyecatch)(void* user, int slot, int file, uint16_t out[72 * 56]);
} bfs_host;

#define BFS_KEY_UP 1
#define BFS_KEY_DOWN 2
#define BFS_KEY_LEFT 3
#define BFS_KEY_RIGHT 4
#define BFS_KEY_A 5
#define BFS_KEY_B 6
#define BFS_KEY_X 7
#define BFS_KEY_Y 8
#define BFS_KEY_PGUP 9   /* a page back in the file window, up in the icon picker */
#define BFS_KEY_PGDN 10

struct bfs;

typedef struct bfs_cursor {
    const signed char (*table)[4]; /* up, down, left, right */
    int count, pos, on;
    void (*cb)(struct bfs* fs, int code, int* pos);
} bfs_cursor;

typedef struct bfs_popup_def {
    int w, h, tw, th, tx, ty, bx, by, spacing;
    int px, py, pz; /* position * 256 */
    int count, cancel;
    struct {
        int grey, msg;
        const char* text; /* shown instead of message `msg` when not NULL (the entries the BIOS does not have) */
    } item[BFS_CARDS];
    const char* const* lines; /* lines of text above the choices (this app's own popups), at (tx, line_y) and `line_h` apart */
    int nlines, line_x, line_y, line_h;
} bfs_popup_def;

typedef struct bfs {
    bmenu* m;
    const bios_rom* rom;
    bfs_host host;
    bfs_card* card; /* BFS_CARDS cards */
    int sd;         /* there is an SD card: files can be copied to it (app_windows) */
    int sd_readonly; /* nothing can be deleted from what BFS_SD shows */
    int sd_go, sd_left; /* bfs_open_sd() was called; BFS_SD was left: bfs_sd_left() */
    int grid_last;  /* the card the cursor was on before BFS_SD was opened */
    int ports;      /* bit n: a controller in port n */
    int pads_ok;    /* bit n: the controller in port n can be selected; -1 (the default): every plugged one */
    int language;   /* 1 English, see btext_message() */
    int date_order; /* 0 year first, 1 month first, 2 day first */
    int pal;
    int anim;

    int state;            /* g_file_state */
    int mode;             /* g_file_mode: 0 one file, 1 several, 2 all of the card */
    int src, dst;         /* g_vmu + 4, + 6 */
    int src_watch, dst_watch; /* DAT_8C38143C / 3E: cards whose removal stops the command */
    int changed;          /* DAT_8C381440 */
    int list[BFS_MAX_FILES], nlist; /* g_vmu + 0x1E, + 0x1A: the files of the command */
    int browse_card;      /* DAT_8C381442: whose file headers are wanted, -1 none */

    /* card grid */
    int g_state, g_result, g_cursor, g_last, g_dest, g_help, g_tick, g_busy_frame, g_ready;
    /* browser */
    int b_state, b_result, b_mode, b_card, b_page, b_cursor, b_blink, b_blink_t, b_same, b_redraw, b_dirty_info;
    int b_saved_page, b_saved_cursor;
    int order[BFS_MAX_FILES];   /* g_vmu 0x389E: display order */
    uint8_t marked[BFS_MAX_FILES]; /* 0x406E: by display position */
    int protected_shown;        /* DAT_8C06F5B8 */
    int eye_slot, eye_file, eye_ok;
    uint16_t eye[72 * 56];
    /* popups and messages */
    int p_state, p_result;
    const bfs_popup_def* p_def;
    int p_help;
    int m_state, m_result, m_id;
    const char* m_text[4]; /* the lines of a message box with this app's own text (bfs_message_box_ with id -1) */
    /* screen_fly_in / out */
    int fly, fly_alpha;
    bfs_cursor cur[2];
    int layer;
    int key;
    int warp;             /* 1 + the cursor position the pointer asked for, 0 none (bfs_point) */
    char pad_name[4][12]; /* what each controller is, shown on the plate while the cursor is on it (bfs_set_pad_name) */
    unsigned pad_name_sig[4];
    float pad_lift[4];
    int slot_model[8];    /* what is in a slot that has no card, 0: nothing (bfs_set_slot_model) */
    bfs_slot_fx slot_fx[8];
    int slot_event;
    int region;           /* the console's, for the rumble pack's name: 0 Japan, 1 North America, 2 Europe; the caller sets it */
    int slot_note, note_shown; /* BFS_NOTE_*; what the message line shows of it */
    int pad_model[4];     /* the model of the device in the port, 0: the ROM's controller (bfs_set_pad_model) */
    int pad_event;        /* 1 + the controller (port) the user picked with A on the card grid, 0 none: bfs_pad_event() */
    int serial_mark;      /* 1 + the slot that carries the Serial VMU's SD card mark, 0 none (bfs_set_serial_slot) */
    /* tables from the ROM */
    const uint8_t* grid_search;  /* 0x8C036FE0 */
    const uint8_t* arrow_tab;    /* 0x8C037124 */
    const uint8_t* arrow_sx;     /* 0x8C037164 */
    const uint8_t* arrow_sy;     /* 0x8C037264 */
    uint32_t card_sig[BFS_SLOTS + 1];
    int plate_sig;
    int gauge_set;               /* the plate's gauge as last set (to clear the scene cache when it changes) */
    float gauge;

    /* memory reset (vmu_format_flow): the icon and colour pickers */
    int f_state, f_page, f_icon, f_cursor, f_transparent, f_blink, f_blink_t;
    int f_look;           /* the flow changes the icon and colour only (no memory reset) */
    uint32_t f_colour;

    bfs_op op;

    /* The app draws the popups itself (bfs_window_get) and a copy asks for the card in one of them, instead of on the card grid. */
    int app_windows;
    int op_wait;    /* frames until the command is handed out: its window is on the screen by then */
    int force;      /* the copy takes protected files too */
    float hit[BFS_CARDS][4]; /* where the app drew the rows (x, y, w, h), for the pointer; w 0: not there */
} bfs;

/* ---- windows drawn by the app (app_windows) ---- */
enum { BFS_WIN_NONE, BFS_WIN_FILES, BFS_WIN_CARD, BFS_WIN_CARDS, BFS_WIN_DELETE, BFS_WIN_REPLACE, BFS_WIN_RESET, BFS_WIN_EXTEND, BFS_WIN_COPYING, BFS_WIN_MESSAGE };
/* The rows of BFS_WIN_FILES (bfs_file_row) */
enum { BFS_ROW_COPY, BFS_ROW_ANYWAY, BFS_ROW_UNPROTECT, BFS_ROW_DELETE, BFS_ROW_CANCEL };

typedef struct bfs_window {
    int kind;    /* BFS_WIN_* */
    int cursor;  /* the row; CARDS: the slot, -1 when there is no other card */
    int card;    /* the slot of the card with the files */
    int dst;     /* REPLACE, COPYING: the slot copied to */
    int op;      /* COPYING: the BFS_OP_* that runs */
    int nfiles, blocks; /* what the command works on (FILES of protected files only: the marked ones) */
    int marked, nprotected; /* FILES: the files marked, and how many of them are protected; CARD: all files of the card */
    int can_copy;
    int readonly; /* nothing can be deleted here */
    const bfs_file* file; /* the first of the files, NULL if none */
    const bfs_popup_def* def;
    const char* text[4]; /* MESSAGE: its lines, NULL after the last */
} bfs_window;

/* Which row `pos` of a BFS_WIN_FILES window is (BFS_ROW_*), -1 none: protected files have more rows. */
int bfs_file_row(const bfs_window* w, int pos);
/* The window that is open now; returns its kind. */
int bfs_window_get(bfs* fs, bfs_window* w);
/* Would the files fit on this card? 0 yes, 2 it cannot be used now, 3 both have a VMU game, 4 not enough room, 5 yes, files of the same name
 * are replaced. *after: its free blocks then (0, 4 and 5). */
int bfs_copy_fit(bfs* fs, int slot, int* after);

void bfs_init(bfs* fs, bmenu* m, const bfs_host* host, bfs_card cards[BFS_CARDS]);
/* Enter the screen (file_screen_enter): replaces the scene. */
void bfs_open(bfs* fs);
/* The card grid waits for a choice (nothing over it, no transition). */
int bfs_grid_idle(const bfs* fs);
/* Opens the files of BFS_SD, whose data must be there (BFS_CARD_READY), from the idle card grid. B goes back to the grid; bfs_sd_left() then
 * says 1, once. */
void bfs_open_sd(bfs* fs);
int bfs_sd_left(bfs* fs);
/* A button (BFS_KEY_*), handled on the next bfs_update(). */
void bfs_key(bfs* fs, int key);
/* One frame, after bmenu_update(). Returns 1 when the screen has been left. */
int bfs_update(bfs* fs);
void bfs_draw(bfs* fs, const bscene_sink* sink);
/* The mouse pointer at (x, y) on the 640x480 picture: whatever the cursor can be on under it (a card, BACK, a file tile, a popup
 * choice, an icon or colour, a button) gets the cursor on the next bfs_update(), as a direction key would. Returns 1 if the pointer
 * is over such a thing, so a click (bfs_key BFS_KEY_A) there can be told from one on nothing. */
int bfs_point(bfs* fs, float x, float y);
/* The areas bfs_point() answers to, for the preview and tests: out[i] = {centre x, centre y, half width, half height, cursor position}. */
int bfs_hit_rects(bfs* fs, float out[][5], int max);
/* Where controller port `port` (0..3) is drawn on the card grid: its centre on the 640x480 picture. Returns 0 when the grid
 * with the controller is not showing (another screen, a popup over it, a screen transition). */
int bfs_pad_px(bfs* fs, int port, float* x, float* y);
/* The controller (port 0..3) the user picked with A in the card grid's top row (the controllers above the cards can be selected: they
 * are lifted like a card), as 1 + the port, 0 when none was picked since the last call. The caller opens that controller's screen. */
int bfs_pad_event(bfs* fs);
/* What controller `port` is, up to 10 characters ("Joy-Con"), for the plate that shows while the cursor is on it. */
void bfs_set_pad_name(bfs* fs, int port, const char* name);
/* Which device is drawn above the port's cards: a BMODEL_PAD_* (pad_kind_model()), 0 the ROM's controller. */
void bfs_set_pad_model(bfs* fs, int port, int model);
/* What is in a slot (0 A1, 1 A2 ... 7 D2) that has no memory card: BMODEL_ACC_*, 0 nothing (the empty socket). A card goes before it. */
void bfs_set_slot_model(bfs* fs, int slot, int model);
/* A on such a slot: 1 + the slot, once; 0 none. The grid stays. */
int bfs_slot_event(bfs* fs);
/* How it moves now (NULL: not at all; then a selected one pulses as a selected card does), and what the message line says about the selected one. */
void bfs_set_slot_fx(bfs* fs, int slot, const bfs_slot_fx* fx);
enum { BFS_NOTE_NONE, BFS_NOTE_RECORDING, BFS_NOTE_PLAYING, BFS_NOTE_SILENT, BFS_NOTE_FAILED };
void bfs_set_slot_note(bfs* fs, int note);
int bfs_slot_at(const bfs* fs); /* the slot the cursor is on, -1 elsewhere */
/* The controller the cursor is on (0..3), -1 when it is on a card or BACK */
int bfs_pad_selected(const bfs* fs);
/* The slot (0 A1, 1 A2, 2 B1 ... 7 D2) whose card carries the small SD card mark of the Serial VMU, -1 for none. The mark is drawn by
 * bfs_draw() with the card: it moves, fades and goes under popups with it. */
void bfs_set_serial_slot(bfs* fs, int slot);
/* The command the caller has to carry out, NULL if none. */
bfs_op* bfs_pending(bfs* fs);

#ifdef __cplusplus
}
#endif

#endif /* BIOS_FILESCR_H */
