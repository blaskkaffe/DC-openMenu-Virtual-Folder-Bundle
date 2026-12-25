/*
 * serial_vmu: the Serial VMU of Derek Pascarella's openMenu 1.7.3, step for step. A serial SD adapter on the console keeps a 128 KB VMU
 * image per game (/sd/OPENMENU/SAVES/<serial>/SLOT1.VMU, TITLE.TXT next to it). Before a game starts, or before an exit to the BIOS, the
 * image is written to the VMU that Settings > Serial VMU names; /sd/OPENMENU/LASTDISC.TXT then says which game ran, and the next time the
 * menu starts the VMU is copied back to the SD card. Files, questions and wording are 1.7.3's, so both menus can share one card. With
 * Serial VMU Slots on there are five images per game (SLOT1..5.VMU, a label in SLOT<n>.TXT): the restore and the backup both ask which.
 *
 * No drawing: a state machine that is stepped once per frame. The front end shows svmu_line() in a window and passes the buttons on.
 */
#pragma once

#include <backend/gd_item.h>

typedef enum svmu_phase {
    SVMU_OFF = 0, /* nothing is going on */
    SVMU_BUSY,    /* copying: nothing to choose */
    SVMU_ASK,     /* a question */
    SVMU_LAUNCH,  /* done: do what svmu_action_get() says */
    SVMU_CLOSE    /* done or cancelled: nothing to start */
} svmu_phase;

/* What the restore is for. */
typedef enum svmu_action { SVMU_GO_GAME, SVMU_GO_CHEATS, SVMU_GO_EXIT } svmu_action;

/* The VMU slot Settings > Serial VMU names, as the File screen numbers them (0 A1, 1 A2, 2 B1 ... 7 D2), -1 when it is off. */
int svmu_slot(void);

/* Serial VMU is on, and this game uses it (it has a serial and is not homebrew or a tool: type "other"). */
int svmu_applies(const gd_item* item);

/* Before a game starts or the menu is left for the BIOS. Afterwards svmu_phase_get() says what to do. */
void svmu_begin_restore(const gd_item* item, svmu_action action);
/* At start: 1 if the last game left a backup to make (the flow has started), else 0. */
int svmu_begin_backup(void);

void svmu_step(void); /* once per frame */
svmu_phase svmu_phase_get(void);
svmu_action svmu_action_get(void);

/* The window: its lines from top to bottom ("" is a gap). *row is the number of the choice a line belongs to, -1 for plain text. */
#define SVMU_LINE_CHARS 45
int svmu_line_count(void);
const char* svmu_line(int index, int* row);
int svmu_row(void);          /* the chosen row, -1 while copying */
int svmu_set_row(int row);   /* the mouse; 1 if the cursor moved */
int svmu_move(int delta);    /* up -1, down +1, wraps; 1 if the cursor moved */
void svmu_accept(void);      /* A */
void svmu_back(void);        /* B */
void svmu_finish(void);      /* the front end has acted on SVMU_LAUNCH / SVMU_CLOSE */

/* The save browser: every image on the SD card (all games, all slots), to copy one onto a card.
 * svmu_browse_start() reads the card on a thread: -1 when there is no SD card (or no memory). svmu_browse_count() is -1 while it
 * reads, then the number of saves (sorted by name, then slot); svmu_browse_name() the line to show. svmu_begin_load() asks
 * "Overwrite the VMU?" and copies (svmu_phase() as for a restore, nothing is started); svmu_take_loaded() then gives the card
 * it went to once (-1 none). svmu_browse_close() frees the list. */
/* What a game's folder of the Serial VMU is called: the game list's name, else its TITLE.TXT, else the serial. */
void svmu_title(const char* serial, char* out, size_t size);
int svmu_browse_start(void);
int svmu_browse_count(void);
const char* svmu_browse_name(int index);
void svmu_browse_close(void);
void svmu_begin_load(int index, int device);
int svmu_take_loaded(void);
