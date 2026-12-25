/* ui_filewin: see ui_filewin.h. */
#include <stdio.h>
#include <string.h>

#include "gfx.h"
#include "ui_filewin.h"
#include "ui_popup.h"

#define ICON 52.0f
#define SAVE_H 80.0f /* a save's icon and three lines */
#define CARD_ROW 40.0f
#define GAUGE_W 170.0f

/* The icon of the save in the window: made when the window opens, let go when it closes. */
static int icon_id = -1;
static const uint8_t* icon_of;

void
ufw_open(void) {
    icon_id = -1;
    icon_of = NULL;
}

static void
icon_free(void) {
    if (icon_id >= 0) {
        gfx_dyn_free(icon_id);
    }
    icon_id = -1;
    icon_of = NULL;
}

static void
draw_icon(const bfs_file* f, float x, float y) {
    const uint8_t* b = f->header == 2 && f->icons ? f->bitmaps : NULL;
    if (b != icon_of) {
        icon_free();
        icon_of = b;
        if (b) {
            static unsigned short px[32 * 32];
            for (int i = 0; i < 32 * 32; i++) {
                const uint8_t v = b[i / 2];
                px[i] = f->palette[i & 1 ? v & 15 : v >> 4];
            }
            icon_id = gfx_dyn_create(px, 32, 32);
        }
    }
    gfx_rect(x - 3.0f, y - 3.0f, ICON + 6.0f, ICON + 6.0f, 0.655f, 0xFFCCCC00u); /* the yellow of the selected tile */
    gfx_rect(x, y, ICON, ICON, 0.66f, 0xFF000000u);
    if (icon_id >= 0) {
        gfx_image(icon_id, x, y, ICON, ICON, 0.67f);
    }
}

/* What the save calls itself, without the blanks at its end; its file name when that is not in Latin letters. */
static const char*
save_title(const bfs_file* f, char* out, size_t size) {
    snprintf(out, size, "%s", f->desc);
    size_t n = strlen(out);
    while (n && out[n - 1] == ' ') {
        out[--n] = '\0';
    }
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)out[i] < 0x20 || (unsigned char)out[i] >= 0x7F) {
            n = 0;
        }
    }
    return n ? out : f->name;
}

static int
bcd(uint8_t v) {
    return (v >> 4) * 10 + (v & 15);
}

static void
draw_save(const bfs* fs, const bfs_window* w, const up_box* b, float y) {
    char line[64], two[64];
    const bfs_file* f = w->file;
    if (!f) {
        return;
    }
    const float x = b->tx + 76.0f, room = b->tw - 76.0f;
    draw_icon(f, b->tx + 4.0f, y + 6.0f);
    const int n = w->kind == BFS_WIN_FILES ? w->marked : w->nfiles;
    if (n > 1) {
        snprintf(line, sizeof(line), "%d files", n);
        up_text(line, x, y - 1.0f, UP_INK, room);
        snprintf(two, sizeof(two), "%s", save_title(f, line, sizeof(line)));
        up_text(two, x, y + 22.0f, UP_SOFT, room);
        up_text("and more", x, y + 45.0f, UP_FAINT, room);
        return;
    }
    const int yy = bcd(f->time[0]) * 100 + bcd(f->time[1]), mo = bcd(f->time[2]), d = bcd(f->time[3]);
    up_text(save_title(f, line, sizeof(line)), x, y - 1.0f, UP_INK, room);
    snprintf(two, sizeof(two), "%s%s", f->name, f->game ? "  VMU game" : "");
    up_text(two, x, y + 22.0f, UP_SOFT, room);
    snprintf(line, sizeof(line), fs->date_order == 0 ? "%04d/%02d/%02d  %02d:%02d" : "%02d/%02d/%04d  %02d:%02d", fs->date_order == 0 ? yy : fs->date_order == 1 ? mo : d,
             fs->date_order == 0 ? mo : fs->date_order == 1 ? d : mo, fs->date_order == 0 ? d : yy, bcd(f->time[4]), bcd(f->time[5]));
    up_text(line, x, y + 45.0f, UP_FAINT, room);
}

static void
row(bfs* fs, const bfs_window* w, const up_box* b, int i, float y, const char* text, int dim) {
    up_row(b, y, text, NULL, (i == w->cursor ? UP_ON : 0) | (dim ? UP_DIM : 0));
    fs->hit[i][0] = b->x, fs->hit[i][1] = y, fs->hit[i][2] = b->w, fs->hit[i][3] = UP_ROW_H;
}

static const char*
slot_name(int slot, char* out) {
    if (slot == BFS_SD) {
        return strcpy(out, "SD");
    }
    out[0] = (char)('A' + slot / 2);
    out[1] = (char)('1' + slot % 2);
    out[2] = '\0';
    return out;
}

/* The cards to copy to, each with how full it is and what the files would take. */
static void
draw_cards(bfs* fs, const bfs_window* w, bscene* s, uint32_t accent, const char* right) {
    char title[80], name[64], slot[4], note[32];
    int shown = 0;
    for (int i = 0; i < BFS_CARDS; i++) {
        shown += i == BFS_SD ? fs->sd && w->card != BFS_SD : i != w->card && fs->card[i].status != BFS_CARD_NONE && fs->card[i].status != BFS_CARD_ERROR;
    }
    const int fit_now = w->cursor >= 0 ? bfs_copy_fit(fs, w->cursor, NULL) : 2;
    const up_box b = up_place(UP_WIDE, (float)(shown ? shown : 1) * CARD_ROW, 1, 240.0f);
    if (w->nfiles > 1) {
        snprintf(title, sizeof(title), "Copy %d files to", w->nfiles);
    } else {
        snprintf(title, sizeof(title), "Copy %.28s to", w->file ? save_title(w->file, name, sizeof(name)) : "");
    }
    up_frame(s, &b, accent, title, right, fit_now == 0 || fit_now == 5 ? "A: Copy  B: Back" : "B: Back");
    float y = b.rows_y;
    if (!shown) {
        up_text(w->card == BFS_SD ? "There is no memory card" : "There is no other memory card", b.tx, y + 7.0f, UP_SOFT, b.tw);
    }
    for (int i = 0; i < BFS_CARDS; i++) {
        const bfs_card* c = &fs->card[i];
        fs->hit[i][2] = 0.0f;
        if (i == w->card || (i == BFS_SD ? !fs->sd : c->status == BFS_CARD_NONE || c->status == BFS_CARD_ERROR)) {
            continue;
        }
        int after = 0;
        const int fit = bfs_copy_fit(fs, i, &after), ok = fit == 0 || fit == 5, on = i == w->cursor;
        const uint32_t ink = on ? UP_INK : ok ? UP_SOFT : UP_FAINT;
        if (on) {
            up_bar(&b, y, CARD_ROW - 4.0f);
        }
        up_text(i == BFS_SD ? "SD card" : slot_name(i, slot), b.tx, y + 5.0f, ink, i == BFS_SD ? GAUGE_W : 40.0f);
        if (i != BFS_SD && c->status == BFS_CARD_READY) {
            up_gauge(s, b.tx + 44.0f, y + 18.0f, GAUGE_W, c->total_blocks, c->total_blocks - c->free_blocks, ok ? c->free_blocks - after : 0);
        }
        if (i == BFS_SD) {
            snprintf(note, sizeof(note), "in OPENMENU/VMU");
        } else if (ok) {
            snprintf(note, sizeof(note), "%d -> %d free", c->free_blocks, after);
        } else {
            snprintf(note, sizeof(note), c->status == BFS_CARD_READING ? "reading.." : c->status == BFS_CARD_UNFORMATTED ? "not formatted" : fit == 3 ? "has a VMU game" : "%d free: too full",
                     c->free_blocks);
        }
        const float nw = (float)gfx_text_width(note);
        up_text(note, b.tx + b.tw - nw, y + 5.0f, ink, nw + 1.0f);
        fs->hit[i][0] = b.x, fs->hit[i][1] = y, fs->hit[i][2] = b.w, fs->hit[i][3] = CARD_ROW;
        y += CARD_ROW;
    }
}

void
ufw_draw(bfs* fs, bscene* s) {
    bfs_window w;
    char title[48], right[24], slot[4], line[48];
    const uint32_t accent = s->object_panel_accent;
    if (!bfs_window_get(fs, &w)) {
        icon_free();
        return;
    }
    const bfs_card* c = &fs->card[w.card];
    slot_name(w.card, slot);
    snprintf(right, sizeof(right), w.blocks == 1 ? "%d block" : "%d blocks", w.blocks);
    gfx_set_on_top(GFX_TOP_POPUP);
    switch (w.kind) {
        case BFS_WIN_FILES: {
            int rows = 0;
            while (bfs_file_row(&w, rows) >= 0) {
                rows++;
            }
            const up_box b = up_place(UP_WIDE, SAVE_H + (float)rows * UP_ROW_H, 1, 240.0f);
            snprintf(title, sizeof(title), w.nprotected == 0 ? (w.card == BFS_SD ? "Save on the %s card" : "Save on %s") : w.can_copy ? "Some are copy protected" : "Copy protected save", slot);
            up_frame(s, &b, accent, title, right, "A: Choose  B: Back");
            draw_save(fs, &w, &b, b.rows_y);
            if (w.marked > w.nfiles) { /* the protected ones stay */
                snprintf(line, sizeof(line), "Copy %d of the %d to %s", w.nfiles, w.marked, w.card == BFS_SD ? "a memory card" : "another card");
            } else {
                snprintf(line, sizeof(line), w.card == BFS_SD ? "Copy to a memory card" : "Copy to another card");
            }
            for (int i = 0; i < rows; i++) {
                const int r = bfs_file_row(&w, i);
                row(fs, &w, &b, i, b.rows_y + SAVE_H + (float)i * UP_ROW_H,
                    r == BFS_ROW_COPY ? line : r == BFS_ROW_ANYWAY ? (w.can_copy ? "Copy all of them anyway" : "Copy anyway")
                    : r == BFS_ROW_UNPROTECT ? "Remove copy protection" : r == BFS_ROW_DELETE ? "Delete" : "Cancel", 0);
            }
            break;
        }
        case BFS_WIN_CARD: {
            static const char* const names[5] = {"Copy all files to another card", "Delete all files (memory reset)", "Change color and logo", "Use full size", "Cancel"};
            const up_box b = up_place(UP_WIDE, 34.0f + 5.0f * UP_ROW_H, 1, 240.0f);
            snprintf(title, sizeof(title), "Memory card %s", slot);
            snprintf(right, sizeof(right), c->nfiles == 1 ? "%d file" : "%d files", c->nfiles);
            if (w.card == BFS_SD) {
                const up_box sd = up_place(UP_WIDE, 2.0f * UP_ROW_H, 1, 240.0f);
                snprintf(line, sizeof(line), w.nprotected ? "Copy %d of the %d saves (%d protected)" : "Copy all saves to a memory card", w.marked - w.nprotected, w.marked, w.nprotected);
                up_frame(s, &sd, accent, "Saves on the SD card", right, "A: Choose  B: Back");
                row(fs, &w, &sd, 0, sd.rows_y, line, 0);
                row(fs, &w, &sd, 1, sd.rows_y + UP_ROW_H, "Cancel", 0);
                break;
            }
            up_frame(s, &b, accent, title, c->status == BFS_CARD_READY ? right : "not formatted", "A: Choose  B: Back");
            if (c->status == BFS_CARD_READY) {
                up_gauge(s, b.tx, b.rows_y + 13.0f, GAUGE_W, c->total_blocks, c->total_blocks - c->free_blocks, 0);
                snprintf(line, sizeof(line), "%d of %d blocks free", c->free_blocks, c->total_blocks);
                up_text(line, b.tx + GAUGE_W + 16.0f, b.rows_y, UP_SOFT, 260.0f);
            }
            for (int i = 0; i < 5; i++) {
                if (i == 0 && w.can_copy && w.nprotected) { /* the protected ones stay */
                    snprintf(line, sizeof(line), "Copy %d of the %d files (%d protected)", w.marked - w.nprotected, w.marked, w.nprotected);
                }
                row(fs, &w, &b, i, b.rows_y + 34.0f + (float)i * UP_ROW_H, i == 0 && w.can_copy && w.nprotected ? line : names[i], i == 0 && !w.can_copy);
            }
            break;
        }
        case BFS_WIN_CARDS: draw_cards(fs, &w, s, accent, right); break;
        case BFS_WIN_DELETE: {
            const up_box b = up_place(UP_WIDE, SAVE_H + 38.0f + 2.0f * UP_ROW_H, 1, 240.0f);
            up_frame(s, &b, accent, w.nfiles > 1 ? "Delete these saves?" : "Delete this save?", right, "A: Choose  B: Back");
            draw_save(fs, &w, &b, b.rows_y);
            const float y = b.rows_y + SAVE_H;
            up_text(slot, b.tx, y, UP_SOFT, 40.0f);
            if (w.card == BFS_SD) {
                snprintf(line, sizeof(line), "The file on the SD card is deleted.");
            } else {
                up_gauge(s, b.tx + 44.0f, y + 13.0f, GAUGE_W, c->total_blocks, c->total_blocks - c->free_blocks - w.blocks, w.blocks);
                snprintf(line, sizeof(line), "%d -> %d free", c->free_blocks, c->free_blocks + w.blocks);
            }
            up_text(line, b.tx + b.tw - (float)gfx_text_width(line), y, UP_SOFT, 420.0f);
            row(fs, &w, &b, 0, y + 38.0f, w.nfiles > 1 ? "No, keep them" : "No, keep it", 0);
            row(fs, &w, &b, 1, y + 38.0f + UP_ROW_H, w.nfiles > 1 ? "Yes, delete them" : "Yes, delete it", 0);
            break;
        }
        case BFS_WIN_REPLACE:
        case BFS_WIN_RESET: {
            const int replace = w.kind == BFS_WIN_REPLACE;
            const up_box b = up_place(UP_WIDE, 58.0f + 2.0f * UP_ROW_H, 1, 240.0f);
            if (replace) {
                slot_name(w.dst, slot);
            }
            snprintf(title, sizeof(title), replace ? "Replace on %s?" : "Erase memory card %s?", slot);
            up_frame(s, &b, accent, title, replace ? right : NULL, "A: Choose  B: Back");
            up_text(replace ? "This card already has a file of the same" : "Every file on the card is deleted.", b.tx, b.rows_y, UP_SOFT, b.tw);
            up_text(replace ? "name. It will be written over." : "They cannot be brought back.", b.tx, b.rows_y + UP_TEXT_H, UP_SOFT, b.tw);
            row(fs, &w, &b, 0, b.rows_y + 58.0f, replace ? "No, keep it" : "No, keep the files", 0);
            row(fs, &w, &b, 1, b.rows_y + 58.0f + UP_ROW_H, replace ? "Yes, replace it" : "Yes, erase the card", 0);
            break;
        }
        case BFS_WIN_EXTEND: {
            const bfs_popup_def* d = w.def;
            const up_box b = up_place(UP_WIDE, (float)(d->nlines - 1) * UP_TEXT_H + 10.0f + 2.0f * UP_ROW_H, 1, 240.0f);
            up_frame(s, &b, accent, d->lines[0], NULL, "A: Choose  B: Back");
            for (int i = 1; i < d->nlines; i++) {
                up_text(d->lines[i], b.tx, b.rows_y + (float)(i - 1) * UP_TEXT_H, UP_SOFT, b.tw);
            }
            for (int i = 0; i < 2; i++) {
                row(fs, &w, &b, i, b.rows_y + (float)(d->nlines - 1) * UP_TEXT_H + 10.0f + (float)i * UP_ROW_H, d->item[i].text, 0);
            }
            break;
        }
        case BFS_WIN_MESSAGE: { /* what came of it: the BIOS's own words */
            int n = 0;
            while (n < 4 && w.text[n]) {
                n++;
            }
            const up_box b = up_place(UP_WIDE, (float)n * UP_TEXT_H + 4.0f, 1, 240.0f);
            up_frame(s, &b, accent, "Memory cards", NULL, "A: OK");
            for (int i = 0; i < n; i++) {
                up_text(w.text[i], b.tx, b.rows_y + (float)i * UP_TEXT_H, UP_INK, b.tw);
            }
            break;
        }
        default: { /* copying, deleting */
            const up_box b = up_place(UP_WIDE, 84.0f, 0, 240.0f);
            const int k = fs->op.current < fs->op.nfiles ? fs->op.current : fs->op.nfiles - 1;
            const int f = k >= 0 ? fs->op.files[k] : -1;
            if (w.op == BFS_OP_COPY) {
                snprintf(title, sizeof(title), "Copying to %s", slot_name(w.dst, slot));
            } else {
                snprintf(title, sizeof(title), w.op == BFS_OP_DELETE ? "Deleting from %s" : "Removing the protection on %s", slot);
            }
            snprintf(right, sizeof(right), "%d/%d", k + 1, fs->op.nfiles);
            up_frame(s, &b, accent, title, right, NULL);
            char name[64];
            up_text(f >= 0 && f < c->nfiles ? save_title(&c->files[f], name, sizeof(name)) : "", b.tx, b.rows_y, UP_INK, b.tw);
            up_progress(s, b.tx, b.rows_y + 38.0f, b.tw, fs->op.progress);
            up_text(w.op == BFS_OP_COPY && w.card != BFS_SD && w.dst != BFS_SD ? "Leave both cards plugged in" : "Leave the card plugged in", b.tx, b.rows_y + 52.0f, UP_FAINT, b.tw);
            break;
        }
    }
    gfx_set_on_top(GFX_TOP_NONE);
}
