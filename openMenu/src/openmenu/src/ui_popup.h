/*
 * ui_popup: the one look of every popup and message window (NEWMENU.md "Popups").
 *
 *   +------------------------------+   the BIOS's window panel, its rim in the colour of the screen
 *   | Title                   3/11 |   white; at the right how far the list is, or a word in grey
 *   | ---------------------------- |
 *   | Label          < Value >     |   rows UP_ROW_H apart, grey; the selected one white on a light bar
 *   | Label            Value       |   arrows beside a value that Left / Right change
 *   |                              |
 *   | (A) Choose  (B) Back         |   what the buttons do, always at the left, B last and always "Back"
 *   +------------------------------+
 *
 * Two widths, in the middle of the screen. Text of a message is UP_TEXT_H apart, a gap UP_GAP_H.
 */
#pragma once

#include <stdint.h>

#include <bios_scene.h>

#define UP_NARROW 420.0f
#define UP_WIDE 520.0f
#define UP_PAD 24.0f   /* from the panel's edge to the text */
#define UP_HEAD_H 48.0f /* the panel's top to the first row */
#define UP_FOOT_H 44.0f /* the last row to the panel's bottom, with the buttons; UP_END_H without */
#define UP_END_H 16.0f
#define UP_ROW_H 27.0f
#define UP_TEXT_H 24.0f
#define UP_GAP_H 10.0f
#define UP_ROWS 8         /* a list shows this many and scrolls */
#define UP_MOST_H 416.0f  /* the panel at most: 24 px of the screen stay free at the top, 40 at the bottom */

#define UP_INK 0xFFFFFFFFu   /* title, selected row, message */
#define UP_SOFT 0xFFC0C0C0u  /* the other rows */
#define UP_FAINT 0xFF909090u /* notes, the counter */
#define UP_OFF 0xFF686868u   /* a row that cannot be chosen now */
#define UP_Z 0.7f            /* depth of the text */

typedef struct {
    float x, y, w, h;   /* the panel */
    float tx, tw;       /* the text column */
    float rows_y;       /* the first row */
    float foot_y;       /* the buttons' line */
} up_box;

enum { UP_ON = 1, UP_DIM = 2, UP_STEP = 4 }; /* selected, cannot be chosen, Left / Right change the value */

/* The box for `body` pixels of rows, its middle at cy (240: the screen's). foot: there is a line of buttons. */
up_box up_place(float width, float body, int foot, float cy);
/* Panel, title and buttons. right: at the title's right, or NULL. keys: as ub_line, or NULL. */
void up_frame(bscene* s, const up_box* b, uint32_t accent, const char* title, const char* right, const char* keys);
/* The same without the panel (the Internet screen has one of its own). */
void up_head(const up_box* b, const char* title, const char* right, const char* keys);
/* The light bar of a selected row of height h. */
void up_bar(const up_box* b, float y, float h);
/* A row at y; value may be NULL. */
void up_row(const up_box* b, float y, const char* label, const char* value, int flags);
/* The scroll bar at the right of the rows, when not all of them are shown. */
void up_scroll(const up_box* b, int first, int shown, int total, float h);
/* `text` cut to `most` pixels with "..". */
void up_text(const char* text, float x, float y, uint32_t ink, float most);
/* The BIOS's own gauge (the model on the card plate of the File screen), 12 px high, its middle at cy: `used` of `total` in its red, then
 * `part` more in yellow. */
void up_gauge(bscene* s, float x, float cy, float w, int total, int used, int part);
/* The glowing bar of the BIOS's copy box, 19 px high; progress 0..1000. */
void up_progress(bscene* s, float x, float cy, float w, int progress);
/* A small green arrow as the BIOS's, its point at y; way -1 points up, 1 down. */
void up_arrow(float cx, float y, int way);
/* ---- for the pages (not popups): text at UP_PAGE_Z, bars behind it ---- */
#define UP_PAGE_Z 0.5f
#define UP_PICK 0xFFA88F7Du  /* the selected row of a page: the BIOS's lit value field */
#define UP_FIELD 0xFF7A5A86u /* a value field that is not selected */
/* Title, a word in grey at the right (NULL: none) and the line 29 px under y. */
void up_title(float x, float y, float w, const char* title, const char* right, float z);
/* The bar of the selected row of a page. */
void up_pick(float x, float y, float w, float h);
void up_scroll_at(float x, float y, float h, int first, int shown, int total, float z);
/* A yellow star, its middle at cx, cy: a favourite. */
void up_star(float cx, float cy, float r, float z);
void up_star_in(float cx, float cy, float r, float z, uint32_t argb);
/* The first of `shown` rows for a list with the cursor at sel. */
int up_first(int sel, int shown);
