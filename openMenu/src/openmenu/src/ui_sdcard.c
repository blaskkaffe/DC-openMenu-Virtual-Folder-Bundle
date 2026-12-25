/* ui_sdcard: see ui_sdcard.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#ifdef USD_HOST_TEST
#include <dirent.h>
#else
#include <kos/fs.h>
#include <kos/thread.h>
#endif

#include <bios_audio.h>
#include <openmenu_savefile.h>

#include "gfx.h"
#include "sd_saves.h"
#include "serial_vmu.h"
#include "ui_files.h"
#include "ui_popup.h"
#include "ui_sdcard.h"

#define SERIAL_SAVES SDS_ROOT "/OPENMENU/SAVES" /* the Serial VMU's images, a folder for each game */
#define MOST 400

enum { K_SAVES, K_PLACE, K_FOLDER, K_IMAGE, K_FILE }; /* in the order they are listed */

typedef struct {
    int kind;
    char name[64];  /* in the folder; K_PLACE: the whole path */
    char title[40]; /* what is shown instead, "" the name */
    long size;      /* K_SAVES: how many */
    time_t when;
} item;

static item* items;
static int item_n, row, is_open;
static char here[SDS_PATH] = SDS_ROOT;
static char came_from[64]; /* the folder B was pressed in: the cursor goes back to it */
static volatile int reading; /* 1 the thread works, 2 it is done */
static int loading;          /* what was picked is being read by the File screen */
static int failed;           /* the folder could not be read */
#ifndef USD_HOST_TEST
static kthread_t* thread;
#endif

static int
cmp(const void* a, const void* b) {
    const item *x = a, *y = b;
    if (x->kind != y->kind) {
        return x->kind - y->kind;
    }
    if (x->kind == K_PLACE) {
        return x->size < y->size ? -1 : 1;
    }
    return strcasecmp(x->title[0] ? x->title : x->name, y->title[0] ? y->title : y->name);
}

static void
place(const char* path, const char* title, int order) {
    struct stat st;
    if (stat(path, &st) == 0) {
        item* t = &items[item_n++];
        t->kind = K_PLACE;
        t->size = order;
        snprintf(t->name, sizeof(t->name), "%s", path);
        snprintf(t->title, sizeof(t->title), "%s", title);
    }
}

static void*
read_folder(void* param) {
    (void)param;
    const int games = !strcasecmp(here, SERIAL_SAVES);
    int saves = 0;
    item_n = 0;
#ifdef USD_HOST_TEST
    struct dirent* e;
    DIR* d = opendir(here);
    failed = d == NULL;
    while (d && item_n < MOST - 3 && (e = readdir(d)) != NULL) {
        char path[SDS_PATH];
        struct stat st;
        const char* name = e->d_name;
        snprintf(path, sizeof(path), "%.180s/%.70s", here, name);
        stat(path, &st);
        const int folder = S_ISDIR(st.st_mode);
        const long size = (long)st.st_size;
        const time_t when = st.st_mtime;
#else
    const dirent_t* e; /* KOS's own calls: they give the size and the date with the name */
    const file_t d = fs_open(here, O_RDONLY | O_DIR);
    failed = d < 0;
    while (d >= 0 && item_n < MOST - 3 && (e = fs_readdir(d)) != NULL) {
        const char* name = e->name;
        const int folder = (e->attr & O_DIR) != 0;
        const long size = e->size;
        const time_t when = e->time;
#endif
        if (name[0] == '.' || strlen(name) >= sizeof(items[0].name) || !strcasecmp(name, "System Volume Information")) {
            continue;
        }
        const int kind = folder ? SDS_OTHER : sds_file_kind(name, size);
        saves += kind == SDS_SAVE;
        if (kind == SDS_SAVE || kind == SDS_PART) {
            continue;
        }
        item* t = &items[item_n++];
        t->kind = folder ? K_FOLDER : kind == SDS_IMAGE ? K_IMAGE : K_FILE;
        t->size = size;
        t->when = when;
        t->title[0] = '\0';
        strcpy(t->name, name);
        int slot, end = 0;
        if (kind == SDS_IMAGE && !strncasecmp(here, SERIAL_SAVES "/", sizeof(SERIAL_SAVES)) && sscanf(name, "%*[Ss]%*[Ll]%*[Oo]%*[Tt]%d.%n", &slot, &end) == 1 && end) {
            snprintf(t->title, sizeof(t->title), "Slot %d", slot);
        }
    }
#ifdef USD_HOST_TEST
    if (d) {
        closedir(d);
    }
#else
    if (d >= 0) {
        fs_close(d);
    }
#endif
    for (int i = 0; games && i < item_n; i++) { /* the folder is closed by now: TITLE.TXT may have to be read */
        if (items[i].kind == K_FOLDER) {
            svmu_title(items[i].name, items[i].title, sizeof(items[i].title));
        }
    }
    if (saves) {
        item* t = &items[item_n++];
        memset(t, 0, sizeof(*t));
        t->kind = K_SAVES;
        t->size = saves;
        snprintf(t->title, sizeof(t->title), "Saves in this folder");
    }
    if (!strcmp(here, SDS_ROOT)) { /* the ways to this menu's own folders */
        place(SDS_SAVES, "Copied saves", 0);
        place(SERIAL_SAVES, "Serial VMU backups", 1);
    }
    qsort(items, (size_t)item_n, sizeof(items[0]), cmp);
    reading = 2;
    return NULL;
}

static void
finish(void) {
#ifndef USD_HOST_TEST
    if (thread) {
        thd_join(thread, NULL);
        thread = NULL;
    }
#endif
}

static void
start_reading(void) {
    row = 0;
    reading = 1;
#ifndef USD_HOST_TEST
    thread = thd_create(0, read_folder, NULL);
    if (thread) {
        thd_set_prio(thread, PRIO_DEFAULT + 4); /* below the menu */
        return;
    }
#endif
    read_folder(NULL);
}

/* Once a frame: the thread is done. */
static void
look(void) {
    if (reading != 2) {
        return;
    }
    finish();
    reading = 0;
    for (int i = 0; came_from[0] && i < item_n; i++) {
        if (!strcmp(items[i].name, came_from)) {
            row = i;
        }
    }
    came_from[0] = '\0';
}

int
usd_open(void) {
    if (!savefile_sd_available()) {
        return -1;
    }
    items = items ? items : calloc(MOST, sizeof(*items));
    if (!items) {
        return -1;
    }
    is_open = 1;
    if (!reading) {
        start_reading();
    }
    return 0;
}

void
usd_close(void) {
    is_open = 0;
    if (!reading) { /* else the thread still writes there: kept for the next time */
        free(items);
        items = NULL;
        item_n = 0;
    }
}

int
usd_is_open(void) {
    return is_open;
}

static void
go_up(void) {
    char* slash = strrchr(here, '/');
    if (!strcmp(here, SDS_SAVES) || !strcasecmp(here, SERIAL_SAVES)) { /* back to where their ways are */
        snprintf(came_from, sizeof(came_from), "%s", here);
        strcpy(here, SDS_ROOT);
    } else {
        snprintf(came_from, sizeof(came_from), "%.63s", slash + 1);
        *slash = '\0';
    }
    start_reading();
}

int
usd_handle(button_t b) {
    const int n = reading ? 0 : item_n;
    int to = row;
    if (loading) {
        return -1;
    }
    switch (b) {
        case BTN_UP: to = n ? (row + n - 1) % n : 0; break;
        case BTN_DOWN: to = n ? (row + 1) % n : 0; break;
        case BTN_LEFT:
        case BTN_PAGE_UP: to = row < UP_ROWS ? 0 : row - UP_ROWS; break;
        case BTN_RIGHT:
        case BTN_PAGE_DOWN: to = !n ? 0 : row + UP_ROWS > n - 1 ? n - 1 : row + UP_ROWS; break;
        case BTN_A: {
            char path[SDS_PATH];
            if (!n || items[row].kind == K_FILE) {
                return BAUDIO_SFX_ERROR;
            }
            const item* t = &items[row];
            if (t->kind == K_SAVES) {
                uif_open_sd(here, 0);
                loading = 1;
                return BAUDIO_SFX_CONFIRM;
            }
            if ((size_t)snprintf(path, sizeof(path), "%s%s%s", t->kind == K_PLACE ? "" : here, t->kind == K_PLACE ? "" : "/", t->name) >= sizeof(path)) {
                return BAUDIO_SFX_ERROR;
            }
            if (t->kind == K_IMAGE) {
                uif_open_sd(path, 1);
                loading = 1;
                snprintf(came_from, sizeof(came_from), "%s", t->name); /* B in the browser: back on this row */
                return BAUDIO_SFX_CONFIRM;
            }
            strcpy(here, path);
            start_reading();
            return BAUDIO_SFX_ENTER;
        }
        case BTN_B:
            if (reading) {
                return -1;
            }
            if (!strcmp(here, SDS_ROOT)) {
                usd_close();
            } else {
                go_up();
            }
            return BAUDIO_SFX_CANCEL;
        case BTN_Y:
            usd_close();
            return BAUDIO_SFX_CANCEL;
        default: return -1;
    }
    if (to == row) {
        return -1;
    }
    row = to;
    return BAUDIO_SFX_CURSOR;
}

int
usd_step(void) {
    const int state = loading ? uif_sd_state() : 1;
    if (state > 0) {
        return 0;
    }
    loading = 0;
    if (state == 0) {
        usd_close();
    } else {
        came_from[0] = '\0';
    }
    return state;
}

int
usd_rows(void) {
    return reading || loading ? 0 : item_n;
}

int*
usd_row(void) {
    return &row;
}

static void
value_of(const item* t, char* out, size_t size) {
    struct tm* tm = t->kind == K_IMAGE && t->when > 0 ? localtime(&t->when) : NULL;
    switch (t->kind) {
        case K_SAVES: snprintf(out, size, "%ld", t->size); break;
        case K_IMAGE:
            if (tm) {
                snprintf(out, size, "%04d-%02d-%02d  Card", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday);
            } else {
                snprintf(out, size, "Card");
            }
            break;
        case K_FILE:
            if (t->size >= 10 << 20) {
                snprintf(out, size, "%ld MB", t->size >> 20);
            } else {
                snprintf(out, size, "%ld KB", (t->size + 1023) >> 10);
            }
            break;
        default: snprintf(out, size, "Folder"); break;
    }
}

void
usd_draw(bscene* s) {
    char title[48], right[24], line[80], value[32];
    const char* message = NULL;
    look();
    const int n = reading ? 0 : item_n, shown = n < UP_ROWS ? n : UP_ROWS;
    if (reading || !n) {
        message = reading ? "Reading the SD card..." : failed ? "The folder cannot be read" : "This folder is empty";
    }
    if (loading) {
        message = "Reading the saves...";
    }
    if (!strcmp(here, SDS_ROOT)) {
        snprintf(title, sizeof(title), "SD card");
    } else if (!strcmp(here, SDS_SAVES)) {
        snprintf(title, sizeof(title), "Copied saves");
    } else if (!strcasecmp(here, SERIAL_SAVES)) {
        snprintf(title, sizeof(title), "Serial VMU backups");
    } else if (!strncasecmp(here, SERIAL_SAVES "/", sizeof(SERIAL_SAVES))) {
        static char serial[24], name[40];
        if (strcmp(serial, strrchr(here, '/') + 1) && !reading) { /* once for a game: it may have to be read from the card */
            snprintf(serial, sizeof(serial), "%s", strrchr(here, '/') + 1);
            svmu_title(serial, name, sizeof(name));
        }
        snprintf(title, sizeof(title), "%s", reading ? "SD card" : name);
    } else {
        snprintf(title, sizeof(title), "%.47s", strrchr(here, '/') + 1);
    }
    gfx_set_on_top(GFX_TOP_POPUP);
    const int busy = reading || loading;
    const up_box b = up_place(UP_WIDE, message ? UP_TEXT_H : (float)shown * UP_ROW_H, !busy, 240.0f);
    snprintf(right, sizeof(right), "%d/%d", row + 1, n);
    const int kind = message ? K_FILE : items[row].kind;
    up_frame(s, &b, s->object_panel_accent, title, message || n <= UP_ROWS ? NULL : right, busy ? NULL : kind == K_FILE ? "B: Back" : "A: Open  B: Back");
    if (message) {
        up_text(message, b.tx, b.rows_y, UP_SOFT, b.tw);
        gfx_set_on_top(GFX_TOP_NONE);
        return;
    }
    const int first = up_first(row, UP_ROWS) > n - shown ? n - shown : up_first(row, UP_ROWS);
    for (int i = 0; i < shown; i++) {
        const item* t = &items[first + i];
        snprintf(line, sizeof(line), "%s", t->title[0] ? t->title : t->name);
        value_of(t, value, sizeof(value));
        up_row(&b, b.rows_y + (float)i * UP_ROW_H, line, value, (first + i == row ? UP_ON : 0) | (t->kind == K_FILE ? UP_DIM : 0));
    }
    up_scroll(&b, first, shown, n, (float)shown * UP_ROW_H);
    gfx_set_on_top(GFX_TOP_NONE);
}
