/* serial_vmu: see serial_vmu.h. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <backend/gd_item.h>
#include <backend/gd_list.h>
#include <openmenu_savefile.h>
#include <openmenu_settings.h>

#include "serial_vmu.h"

#ifndef SVMU_HOST_TEST
#include <dc/maple.h>
#include <dc/maple/vmu.h>
#include <fat/fs_fat.h>
#include <kos/fs.h>
#include <kos/thread.h>

#include "backend/dcnow_net.h"
#include "vm2/vm2_api.h"
#include "vmu_lcd_utils.h"
#define SVMU_SD "/sd"
#define SVMU_EMPTY_VMU "/cd/EMPTY.VMU" /* a BIOS-formatted blank card, on the menu disc */
#endif

#define BLOCKS 256
#define BLOCK_SIZE 512
#define TOTAL_SIZE (BLOCKS * BLOCK_SIZE)
#define SAVES_DIR SVMU_SD "/OPENMENU/SAVES"
#define LASTDISC SVMU_SD "/OPENMENU/LASTDISC.TXT"
#define NUM_SLOTS 5
#define NUM_DEVICES 8
#define LABEL_MAX 28
#define MAX_LINES 24

enum { ST_IDLE, ST_BUSY, ST_NO_SD, ST_NO_SD_BACKUP, ST_NO_VMU, ST_FIRST_TIME, ST_CORRUPT, ST_WIPE_CONFIRM, ST_RESTORE_FAILED,
       ST_BACKUP_FAILED, ST_SLOT_SELECT, ST_LOAD_CONFIRM, ST_LOAD_FAILED };
enum { MODE_RESTORE, MODE_BACKUP, MODE_WIPE, MODE_LOAD };

static struct {
    svmu_phase phase;
    svmu_action action;
    int state;                    /* ST_*: the question, or the copy */
    int mode;                     /* MODE_*: what is copied */
    int is_backup;
    char serial[16];
    char name[128];
    int device;                   /* 0..7: A1 A2 B1 B2 C1 C2 D1 D2 */
    int slot;                     /* 1..5: the image of the game (SLOT<n>.VMU); 1 without Serial VMU Slots */
    int block;
    int error_block;              /* where the copy failed, -1 when it was not a block */
    long file_size;               /* of an image with the wrong size */
    uint8_t* buffer;
    /* the window */
    int lines, rows, row;
    char line[MAX_LINES][SVMU_LINE_CHARS + 1];
    int8_t line_row[MAX_LINES];
    /* the device picker */
    int devices, picked;
    uint8_t present[NUM_DEVICES];
    char type[NUM_DEVICES][16];
    /* the slots */
    char slot_when[NUM_SLOTS][24];
    char slot_label[NUM_SLOTS][LABEL_MAX + 1];
} s;
static int loaded_device = -1; /* the card a save browser copy went to (svmu_take_loaded) */

/* ---- Paths and the files ---- */

static int
device_of_setting(void) {
    return sf_serial_vmu[0] == SERIAL_VMU_OFF ? -1 : (int)(sf_serial_vmu[0] - SERIAL_VMU_A1);
}

int
svmu_slot(void) {
    return device_of_setting();
}

static int
ensure_dirs(const char* serial) {
    struct stat st;
    char path[256];
    if (stat(SVMU_SD "/OPENMENU", &st) != 0 && mkdir(SVMU_SD "/OPENMENU", 0755) != 0) {
        return -1;
    }
    if (stat(SAVES_DIR, &st) != 0 && mkdir(SAVES_DIR, 0755) != 0) {
        return -1;
    }
    if (serial) {
        snprintf(path, sizeof(path), "%s/%s", SAVES_DIR, serial);
        if (stat(path, &st) != 0 && mkdir(path, 0755) != 0) {
            return -1;
        }
    }
    return 0;
}

static void
sync_sd(void) {
#ifndef SVMU_HOST_TEST
    fs_fat_sync(SVMU_SD);
#endif
}

static void
slot_path(const char* serial, int slot, char* out, size_t size) {
    snprintf(out, size, "%s/%s/SLOT%d.VMU", SAVES_DIR, serial, slot);
}

static void read_path(const char* serial, int slot, char* out, size_t size);

/* 0 = there and the right size, 1 = not there, 2 = the wrong size */
static int
file_status(const char* serial, int slot, long* size) {
    char path[256];
    struct stat st;
    read_path(serial, slot, path, sizeof(path));
    *size = 0;
    if (stat(path, &st) != 0) {
        return 1;
    }
    *size = (long)st.st_size;
    return st.st_size == TOTAL_SIZE ? 0 : 2;
}

static int
read_image(const char* path, uint8_t* buf) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    ssize_t n = read(fd, buf, TOTAL_SIZE);
    close(fd);
    return n == TOTAL_SIZE ? 0 : -1;
}

/* SLOT<n>.NEW: the image being written. It is written whole first, then the image itself; a write that stops halfway (SD card
 * full or pulled, power off) leaves either the old image or the finished .NEW, never only half of one. The FAT driver has no
 * rename, so the copy is written twice. */
static void
new_path(const char* serial, int slot, char* out, size_t size) {
    snprintf(out, size, "%s/%s/SLOT%d.NEW", SAVES_DIR, serial, slot);
}

/* The image to read: SLOT<n>.NEW when it is there whole (the last backup stopped before the image itself was written), else
 * SLOT<n>.VMU. */
static void
read_path(const char* serial, int slot, char* out, size_t size) {
    struct stat st;
    new_path(serial, slot, out, size);
    if (stat(out, &st) == 0 && st.st_size == TOTAL_SIZE) {
        return;
    }
    slot_path(serial, slot, out, size);
}

static int
write_file(const char* path, const uint8_t* buf) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return -1;
    }
    ssize_t n = write(fd, buf, TOTAL_SIZE);
    int rc = close(fd);
    sync_sd();
    return n == TOTAL_SIZE && rc == 0 ? 0 : -1;
}

static int
write_image(const char* serial, int slot, const uint8_t* buf) {
    char path[256], tmp[256];
    if (ensure_dirs(serial) != 0) {
        return -1;
    }
    slot_path(serial, slot, path, sizeof(path));
    new_path(serial, slot, tmp, sizeof(tmp));
    if (write_file(tmp, buf) != 0) {
        unlink(tmp); /* the old image is untouched */
        sync_sd();
        return -1;
    }
    if (write_file(path, buf) == 0) {
        unlink(tmp);
        sync_sd();
    } /* else the .NEW stays and is what the next restore reads */
    return 0;
}

static void
write_title(const char* serial, const char* title) {
    char path[256];
    if (!title[0] || ensure_dirs(serial) != 0) {
        return;
    }
    snprintf(path, sizeof(path), "%s/%s/TITLE.TXT", SAVES_DIR, serial);
    char old[132];
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, old, sizeof(old));
        close(fd);
        if (n == (ssize_t)strlen(title) && memcmp(old, title, (size_t)n) == 0) {
            return; /* already there */
        }
    }
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, title, strlen(title));
        close(fd);
        sync_sd();
    }
}

/* LASTDISC.TXT: "<serial>-<slot>", as 1.7.1 writes it (a slot suffix is how its Slots mode tells which image to back up). */
static void
write_lastdisc(const char* serial, int slot) {
    char text[32];
    if (ensure_dirs(NULL) != 0) {
        return;
    }
    snprintf(text, sizeof(text), "%s-%d", serial, slot);
    int fd = open(LASTDISC, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, text, strlen(text));
        close(fd);
        sync_sd();
    }
}

static void
clear_lastdisc(void) {
    unlink(LASTDISC);
    sync_sd();
}

/* The serial and the slot out of LASTDISC.TXT: "HDR-0000-2" is serial "HDR-0000", slot 2; no suffix means slot 1. */
static int
parse_lastdisc(const char* text, char* serial, size_t size) {
    const char* hyphen = strrchr(text, '-');
    if (hyphen && hyphen[1] >= '1' && hyphen[1] <= '5' && hyphen[2] == '\0') {
        size_t len = (size_t)(hyphen - text);
        len = len < size - 1 ? len : size - 1;
        memcpy(serial, text, len);
        serial[len] = '\0';
        return hyphen[1] - '0';
    }
    snprintf(serial, size, "%s", text);
    return 1;
}

static int
read_lastdisc(char* out, size_t size) {
    int fd = open(LASTDISC, O_RDONLY);
    if (fd < 0) {
        return 0;
    }
    ssize_t n = read(fd, out, size - 1);
    close(fd);
    if (n <= 0) {
        return 0;
    }
    out[n] = '\0';
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) {
        out[--n] = '\0';
    }
    return n > 0;
}

/* ---- The VMU ---- */

#ifndef SVMU_HOST_TEST
static maple_device_t*
vmu_dev(int device) {
    maple_device_t* dev = maple_enum_dev(device / 2, device % 2 == 0 ? 1 : 2);
    return dev && dev->valid && (dev->info.functions & MAPLE_FUNC_MEMCARD) ? dev : NULL;
}
static int
vmu_read_block(int device, int block, uint8_t* out) {
    maple_device_t* dev = vmu_dev(device);
    return dev && vmu_block_read(dev, (uint16_t)block, out) == MAPLE_EOK ? 0 : -1;
}
static int
vmu_write_block(int device, int block, const uint8_t* in) {
    maple_device_t* dev = vmu_dev(device);
    return dev && vmu_block_write(dev, (uint16_t)block, in) == MAPLE_EOK ? 0 : -1;
}
static int
vmu_present(int device) {
    return vmu_dev(device) != NULL;
}
static const char*
vmu_type(int device) {
    return get_vmu_type_name(vmu_dev(device));
}
/* The access picture on the VMU's screen while it is copied, then the logo again. */
static void
vmu_lcd(int device, int busy) {
    maple_device_t* dev = vmu_dev(device);
    if (busy) {
        savefile_set_lcd_busy(true);
    }
    if (dev && (dev->info.functions & MAPLE_FUNC_LCD)) {
        vmu_draw_lcd_auto(dev, busy ? savefile_lcd_access() : savefile_lcd_logo());
    }
    if (!busy) {
        savefile_set_lcd_busy(false);
    }
}
/* "Retry detection": the card is looked for again, unless a connection may be using the port's pins. */
static void
retry_sd(void) {
    dcnow_status_t conn;
    dcnow_conn_poll(&conn);
    if (!savefile_sd_available() && conn.state != DCNOW_CONN_CONNECTING && conn.state != DCNOW_CONN_ONLINE) {
        savefile_refresh_sd_status();
    }
}
#else
const char* vmu_type(int device);
void vmu_lcd(int device, int busy);
void retry_sd(void);
int vmu_read_block(int device, int block, uint8_t* out);
int vmu_write_block(int device, int block, const uint8_t* in);
int vmu_present(int device);
#endif

/* ---- What the window shows -------------------------------------------------------------------------------------------- */

static void
add_line(int row, const char* fmt, ...) {
    va_list ap;
    if (s.lines >= MAX_LINES) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(s.line[s.lines], sizeof(s.line[0]), fmt, ap);
    va_end(ap);
    s.line_row[s.lines++] = (int8_t)row;
}

#define TEXT(...) add_line(-1, __VA_ARGS__)
#define GAP() add_line(-1, "%s", "")
#define ROW(...) add_line(s.rows++, __VA_ARGS__)

/* "SERIAL - Name", cut with "..." when it is too long for the window. */
static void
add_game_line(void) {
    int name_max = SVMU_LINE_CHARS - ((int)strlen(s.serial) + 3);
    if (name_max < 4) {
        TEXT("%s", s.serial);
    } else if ((int)strlen(s.name) <= name_max) {
        TEXT("%s - %s", s.serial, s.name);
    } else {
        TEXT("%s - %.*s...", s.serial, name_max - 3, s.name);
    }
    GAP();
}

/* The wording is openMenu 1.7.3's, for a launch and for an exit to the BIOS. */
static void
build_view(void) {
    const int is_exit = s.action == SVMU_GO_EXIT;
    const char* const go = is_exit ? "Exit" : "Launch";
    const char port = (char)('A' + s.device / 2);
    const int socket = s.device % 2 + 1;
    s.lines = s.rows = 0;
    switch (s.state) {
        case ST_NO_SD:
            TEXT("Serial SD adapter not detected.");
            GAP();
            TEXT("Per-game Serial VMUs are not available.");
            GAP();
            ROW("Retry detection");
            ROW("%s without Serial VMU", go);
            ROW("Cancel");
            break;
        case ST_NO_SD_BACKUP:
            add_game_line();
            TEXT("Backup pending, but no serial SD card found.");
            GAP();
            ROW("Retry detection");
            ROW("Skip for now (ask again on next boot)");
            ROW("Skip entirely");
            break;
        case ST_NO_VMU:
            add_game_line();
            TEXT("No VMU in Port %c Socket %d.", port, socket);
            GAP();
            TEXT(s.is_backup ? "Select a VMU for this backup." : "Select a VMU for this restore.");
            GAP();
            for (int i = 0; i < NUM_DEVICES; i++) { /* the devices present are the first rows, in port order */
                const char* mark = s.picked == i && s.row >= s.devices ? " <" : "";
                char what[40];
                if (i % 2 == 0) {
                    snprintf(what, sizeof(what), "Port %c - Socket 1: %s%s", 'A' + i / 2, s.present[i] ? s.type[i] : "None", mark);
                } else {
                    snprintf(what, sizeof(what), "           Socket 2: %s%s", s.present[i] ? s.type[i] : "None", mark);
                }
                if (s.present[i]) {
                    ROW("%s", what);
                } else {
                    TEXT("%s", what);
                }
            }
            GAP();
            ROW("Use selected");
            if (s.is_backup) {
                ROW("Skip for now (ask again on next boot)");
                ROW("Skip entirely");
            } else {
                ROW(is_exit ? "Cancel exit" : "Cancel launch");
                ROW("%s without Serial VMU restore/backup", go);
            }
            break;
        case ST_FIRST_TIME:
            add_game_line();
            TEXT("No existing Serial VMU found.");
            GAP();
            TEXT("Choose how to initialize connected VMU.");
            GAP();
            ROW("Start fresh and format VMU");
            ROW(is_exit ? "Exit to BIOS with VMU as is" : "Launch with VMU as is");
            ROW("%s without Serial VMU restore/backup", go);
            ROW("Cancel");
            break;
        case ST_CORRUPT:
            add_game_line();
            TEXT("Serial VMU is corrupted.");
            GAP();
            TEXT("Expected %d bytes, found %ld.", TOTAL_SIZE, s.file_size);
            GAP();
            TEXT("A new Serial VMU will be created.");
            GAP();
            ROW("Start fresh and format VMU");
            ROW(is_exit ? "Exit to BIOS with VMU as is" : "Launch with VMU as is");
            ROW("Cancel");
            break;
        case ST_WIPE_CONFIRM:
            add_game_line();
            TEXT("Format VMU in Port %c Socket %d?", port, socket);
            GAP();
            TEXT("All data on this VMU will be lost.");
            GAP();
            ROW("Yes");
            ROW("No");
            break;
        case ST_RESTORE_FAILED:
        case ST_BACKUP_FAILED: {
            const char* const what = s.state == ST_BACKUP_FAILED ? "backup" : "restore";
            add_game_line();
            if (s.error_block >= 0) {
                TEXT("Failed to %s save at block %d.", what, s.error_block);
            } else {
                TEXT("Failed to %s save.", what);
            }
            GAP();
            ROW("Retry");
            if (s.state == ST_BACKUP_FAILED) {
                ROW("Skip for now (ask again on next boot)");
                ROW("Skip entirely");
            } else {
                ROW("%s with VMU as is (back up on return)", go);
                ROW("%s without Serial VMU restore/backup", go);
                ROW("Cancel");
            }
            break;
        }
        case ST_SLOT_SELECT:
            add_game_line();
            TEXT(s.is_backup ? "Select a Serial VMU slot for backup." : "Select a Serial VMU slot to restore.");
            GAP();
            for (int i = 0; i < NUM_SLOTS; i++) {
                ROW("Slot %d (%s)", i + 1, s.slot_when[i]);
                if (s.slot_label[i][0]) {
                    add_line(s.rows - 1, "%s", s.slot_label[i]); /* a second line of the same row */
                }
            }
            GAP();
            if (s.is_backup) {
                ROW("Skip for now (ask again on next boot)");
                ROW("Skip entirely");
            } else {
                ROW("%s without Serial VMU restore/backup", go);
                ROW(is_exit ? "Cancel exit" : "Cancel launch");
            }
            break;
        case ST_BUSY:
            add_game_line();
            TEXT(s.mode == MODE_BACKUP ? "Backing up Serial VMU..."
                 : s.mode == MODE_WIPE ? "Formatting VMU..."
                 : s.mode == MODE_LOAD ? "Copying the save to the VMU..."
                                       : "Restoring Serial VMU...");
            GAP();
            if (s.mode == MODE_WIPE) {
                TEXT("Block %d / %d", s.block, BLOCKS);
            } else {
                TEXT("Block %d / %d (%d KB)", s.block, BLOCKS, s.block * BLOCK_SIZE / 1024);
            }
            break;
        case ST_LOAD_CONFIRM: /* the save browser's own two questions */
            add_game_line();
            TEXT("Copy slot %d to Port %c Socket %d?", s.slot, port, socket);
            GAP();
            TEXT("All data on this VMU will be lost.");
            GAP();
            ROW("Yes");
            ROW("No");
            break;
        case ST_LOAD_FAILED:
            add_game_line();
            if (!savefile_sd_available()) {
                TEXT("Serial SD adapter not detected.");
            } else if (s.error_block >= 0) {
                TEXT("Failed to copy save at block %d.", s.error_block);
            } else {
                TEXT("Failed to copy save.");
            }
            GAP();
            ROW("Retry");
            ROW("Cancel");
            break;
        default: break;
    }
}

static void
free_buffer(void) {
    free(s.buffer);
    s.buffer = NULL;
}

static void
go(int state) {
    free_buffer();
    s.state = state;
    s.phase = SVMU_ASK;
    s.row = 0;
    build_view();
}

/* ---- The device picker ("No VMU in Port A Socket 1") -------------------------------------------------------------------- */

/* Reads which memory cards are there. A device's kind is asked for when it appears only: that is a question over the bus. Returns the
 * number of the device that was plugged in since the last call, -1 when none was; *changed tells of any change. */
static int
scan_devices(int* changed) {
    int inserted = -1;
    *changed = 0;
    s.devices = 0;
    for (int i = 0; i < NUM_DEVICES; i++) {
        int now = vmu_present(i);
        if (now != s.present[i]) {
            *changed = 1;
            if (now) {
                inserted = i;
                snprintf(s.type[i], sizeof(s.type[i]), "%s", vmu_type(i));
            }
        }
        s.present[i] = (uint8_t)now;
        s.devices += now;
    }
    return inserted;
}

static int
row_to_device(int row) {
    for (int i = 0; i < NUM_DEVICES; i++) {
        if (s.present[i] && row-- == 0) {
            return i;
        }
    }
    return -1;
}

static int
device_to_row(int device) {
    int row = 0;
    for (int i = 0; i < NUM_DEVICES; i++) {
        if (s.present[i]) {
            if (i == device) {
                return row;
            }
            row++;
        }
    }
    return -1;
}

static void
go_no_vmu(void) {
    int changed;
    memset(s.present, 0, sizeof(s.present));
    s.picked = -1;
    scan_devices(&changed);
    go(ST_NO_VMU);
    s.row = s.devices > 0 ? 0 : s.devices + 1; /* the first device, or "Cancel" / "Skip for now" */
    build_view();
}

/* Once per frame while the picker is up: the cursor follows the device it is on, and goes to a device that is plugged in. */
static void
follow_devices(void) {
    int changed;
    int on_device = s.row < s.devices ? row_to_device(s.row) : -1;
    int on_button = s.row - s.devices;
    int inserted = scan_devices(&changed);
    if (!changed) {
        return;
    }
    if (inserted >= 0) {
        s.row = device_to_row(inserted);
    } else if (on_device >= 0) {
        if (!s.present[on_device]) { /* it was pulled out: the next one there is, else past "Use selected" */
            int next = -1;
            for (int i = 1; i <= NUM_DEVICES && next < 0; i++) {
                next = s.present[(on_device + i) % NUM_DEVICES] ? (on_device + i) % NUM_DEVICES : -1;
            }
            on_device = next;
        }
        s.row = on_device >= 0 ? device_to_row(on_device) : s.devices + 1;
    } else {
        s.row = s.devices + on_button;
    }
    if (s.picked >= 0 && !s.present[s.picked]) {
        s.picked = -1;
    }
    if (s.picked < 0 && s.row == s.devices) { /* not on "Use selected" with nothing selected */
        s.row = s.devices > 0 ? s.devices - 1 : s.devices + 1;
    }
    build_view();
}

/* ---- The slots ---------------------------------------------------------------------------------------------------------- */

/* The time of each slot's image and its label (SLOT<n>.TXT). Returns how many slots hold an image. */
static int
read_slots(void) {
    int used = 0;
    for (int i = 0; i < NUM_SLOTS; i++) {
        char path[256], text[64];
        struct stat st;
        read_path(s.serial, i + 1, path, sizeof(path));
        snprintf(s.slot_when[i], sizeof(s.slot_when[i]), "EMPTY");
        s.slot_label[i][0] = '\0';
        if (stat(path, &st) == 0 && st.st_size > 0) {
            struct tm* tm = st.st_mtime > 0 ? localtime(&st.st_mtime) : NULL;
            used++;
            if (!tm || strftime(s.slot_when[i], sizeof(s.slot_when[i]), "%Y-%m-%d %H:%M:%S", tm) == 0) {
                snprintf(s.slot_when[i], sizeof(s.slot_when[i]), "UNKNOWN");
            }
        }
        snprintf(path, sizeof(path), "%s/%s/SLOT%d.TXT", SAVES_DIR, s.serial, i + 1);
        int fd = open(path, O_RDONLY);
        if (fd < 0) {
            continue;
        }
        ssize_t n = read(fd, text, sizeof(text) - 1);
        close(fd);
        if (n <= 0) {
            continue;
        }
        text[n] = '\0';
        while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == ' ')) {
            text[--n] = '\0';
        }
        char* start = text + strspn(text, " \t");
        start[strcspn(start, "\r\n")] = '\0';
        if (strlen(start) > LABEL_MAX) {
            snprintf(s.slot_label[i], sizeof(s.slot_label[i]), "%.*s...", LABEL_MAX - 3, start);
        } else {
            snprintf(s.slot_label[i], sizeof(s.slot_label[i]), "%.*s", LABEL_MAX, start);
        }
    }
    return used;
}

/* ---- Flows -------------------------------------------------------------------------------------------------------------- */

static void
start_copy(int mode) {
    s.mode = mode;
    s.block = 0;
    s.error_block = -1;
    s.state = ST_BUSY;
    s.phase = SVMU_BUSY;
    vmu_lcd(s.device, 1);
    build_view();
}

/* A failure without a block number (no memory, the file could not be read or written). */
static void
fail(int state) {
    s.error_block = -1;
    go(state);
}

static void
start_restore_flow(void) {
    free_buffer();
    if (!savefile_sd_available()) {
        go(ST_NO_SD);
        return;
    }
    if (!vmu_present(s.device)) {
        go_no_vmu();
        return;
    }
    switch (file_status(s.serial, s.slot, &s.file_size)) {
        case 1: go(ST_FIRST_TIME); return;
        case 2: go(ST_CORRUPT); return;
        default: break;
    }
    char path[256];
    read_path(s.serial, s.slot, path, sizeof(path));
    s.buffer = malloc(TOTAL_SIZE);
    if (!s.buffer || read_image(path, s.buffer) != 0) {
        fail(ST_RESTORE_FAILED);
        return;
    }
    start_copy(MODE_RESTORE);
}

static void
start_backup_flow(void) {
    free_buffer();
    if (!savefile_sd_available()) {
        go(ST_NO_SD_BACKUP);
        return;
    }
    if (!vmu_present(s.device)) {
        go_no_vmu();
        return;
    }
    s.buffer = malloc(TOTAL_SIZE);
    if (!s.buffer) {
        fail(ST_BACKUP_FAILED);
        return;
    }
    start_copy(MODE_BACKUP);
}

static void
start_flow(void) {
    if (s.is_backup) {
        start_backup_flow();
    } else {
        start_restore_flow();
    }
}

/* The slot is picked first when Serial VMU Slots is on, for the restore (unless every slot is empty: slot 1) and for the backup (the
 * cursor on the slot the game was started from). */
static void
choose_slot(int remembered) {
    s.slot = 1;
    if (sf_serial_vmu_multislot[0] == SERIAL_VMU_MULTISLOT_ON && savefile_sd_available()) {
        int used = read_slots();
        if (s.is_backup || used > 0) {
            go(ST_SLOT_SELECT);
            s.row = s.is_backup ? remembered - 1 : 0;
            return;
        }
    }
    start_flow();
}

/* "Start fresh": the blank card image is on the menu disc. When it cannot be read the question stays. */
static void
start_wipe(void) {
    free_buffer();
    if (!vmu_present(s.device)) {
        return;
    }
    s.buffer = malloc(TOTAL_SIZE);
    if (!s.buffer || read_image(SVMU_EMPTY_VMU, s.buffer) != 0) {
        free_buffer();
        return;
    }
    start_copy(MODE_WIPE);
}

/* The save browser's copy: an image of the SD card onto a card, nothing started. */
static void
start_load_flow(void) {
    char path[256];
    free_buffer();
    slot_path(s.serial, s.slot, path, sizeof(path));
    s.buffer = savefile_sd_available() && vmu_present(s.device) ? malloc(TOTAL_SIZE) : NULL;
    if (!s.buffer || read_image(path, s.buffer) != 0) {
        fail(ST_LOAD_FAILED);
        return;
    }
    start_copy(MODE_LOAD);
}

/* Start, with the note for the backup at the next boot. */
static void
launch(void) {
    free_buffer();
    write_lastdisc(s.serial, s.slot);
    write_title(s.serial, s.name);
    s.phase = SVMU_LAUNCH;
}

/* Start without any Serial VMU record. */
static void
launch_plain(void) {
    free_buffer();
    s.phase = SVMU_LAUNCH;
}

static void
leave(void) {
    free_buffer();
    s.phase = SVMU_CLOSE;
}

static void
skip_entirely(void) {
    clear_lastdisc();
    leave();
}

/* From "Format VMU?" back to the question before it: which one that was, the file tells. */
static void
back_from_wipe(void) {
    go(file_status(s.serial, s.slot, &s.file_size) == 2 ? ST_CORRUPT : ST_FIRST_TIME);
}

/* ---- Public ------------------------------------------------------------------------------------------------------------- */

int
svmu_applies(const gd_item* item) {
    return item && item->product[0] && strcmp(item->type, "other") != 0 && sf_serial_vmu[0] != SERIAL_VMU_OFF;
}

void
svmu_begin_restore(const gd_item* item, svmu_action action) {
    free_buffer();
    memset(&s, 0, sizeof(s));
    snprintf(s.serial, sizeof(s.serial), "%s", item->product);
    snprintf(s.name, sizeof(s.name), "%s", item->name);
    s.action = action;
    s.error_block = -1;
    s.device = device_of_setting();
    choose_slot(1);
}

int
svmu_begin_backup(void) {
    char text[32];
    if (sf_serial_vmu[0] == SERIAL_VMU_OFF || !savefile_sd_available() || !read_lastdisc(text, sizeof(text))) {
        return 0;
    }
    free_buffer();
    memset(&s, 0, sizeof(s));
    int remembered = parse_lastdisc(text, s.serial, sizeof(s.serial));
    const gd_item* g = list_find_by_product(s.serial);
    snprintf(s.name, sizeof(s.name), "%s", g ? g->name : "");
    s.is_backup = 1;
    s.error_block = -1;
    s.device = device_of_setting();
    choose_slot(remembered);
    return s.phase != SVMU_OFF;
}

enum { XFER_OK, XFER_VMU_FAILED, XFER_SD_FAILED };

static int
transfer_block(int block) {
    return s.mode == MODE_BACKUP ? vmu_read_block(s.device, block, s.buffer + block * BLOCK_SIZE)
                                 : vmu_write_block(s.device, block, s.buffer + block * BLOCK_SIZE);
}

/* After the copy (all blocks, and for a backup the SD file): what to do next. */
static void
xfer_finish(int rc) {
    vmu_lcd(s.device, 0);
    s.error_block = rc == XFER_VMU_FAILED ? s.block : -1;
    switch (s.mode) {
        case MODE_BACKUP:
            if (rc != XFER_OK) {
                go(ST_BACKUP_FAILED);
                return;
            }
            write_title(s.serial, s.name);
            skip_entirely(); /* done: the note goes */
            break;
        case MODE_LOAD:
            if (rc != XFER_OK) {
                go(ST_LOAD_FAILED);
                return;
            }
            loaded_device = s.device;
            leave();
            break;
        case MODE_WIPE: launch(); break; /* also when a block could not be written, as 1.7.3 */
        default:
            if (rc != XFER_OK) {
                go(ST_RESTORE_FAILED);
                return;
            }
            launch();
            break;
    }
}

#ifndef SVMU_HOST_TEST
static kthread_t* xfer_thd;
static volatile int xfer_done, xfer_rc;

static void*
xfer_main(void* param) {
    (void)param;
    int rc = XFER_OK;
    for (; s.block < BLOCKS; s.block++) { /* s.block is read by the window for the progress */
        if (transfer_block(s.block) != 0) {
            rc = XFER_VMU_FAILED;
            break;
        }
    }
    if (rc == XFER_OK && s.mode == MODE_BACKUP && write_image(s.serial, s.slot, s.buffer) != 0) {
        rc = XFER_SD_FAILED;
    }
    xfer_rc = rc;
    xfer_done = 1;
    return NULL;
}
#endif

void
svmu_step(void) {
    if (s.phase == SVMU_ASK && s.state == ST_NO_VMU) {
        follow_devices();
        return;
    }
    if (s.phase != SVMU_BUSY) {
        return;
    }
    build_view(); /* the block counter */
#ifndef SVMU_HOST_TEST
    /* The copy runs on a thread: every VMU block read or write waits for the next maple cycle (a vblank), so one block per
     * frame on the menu's thread held it to 30 fps for the 256 blocks; the 128 KB SD write at the end of a backup stalls too. */
    if (!xfer_thd && !xfer_done) {
        xfer_thd = thd_create(0, xfer_main, NULL);
        if (xfer_thd) {
            thd_set_prio(xfer_thd, PRIO_DEFAULT + 4); /* below the menu: the SD writes keep the CPU busy (an SD card on the serial port is driven by it) */
            return;
        }
        /* no thread: one block per frame here, as before */
    } else if (xfer_thd) {
        if (!xfer_done) {
            return;
        }
        thd_join(xfer_thd, NULL);
        xfer_thd = NULL;
    }
    if (xfer_done) {
        int rc = xfer_rc;
        xfer_done = 0;
        xfer_finish(rc);
        return;
    }
#endif
    if (s.block < BLOCKS) {
        if (transfer_block(s.block) != 0) {
            xfer_finish(XFER_VMU_FAILED);
            return;
        }
        s.block++;
        return;
    }
    xfer_finish(s.mode == MODE_BACKUP && write_image(s.serial, s.slot, s.buffer) != 0 ? XFER_SD_FAILED : XFER_OK);
}

svmu_phase
svmu_phase_get(void) {
    return s.phase;
}

svmu_action
svmu_action_get(void) {
    return s.action;
}

int
svmu_line_count(void) {
    return s.lines;
}

const char*
svmu_line(int index, int* row) {
    if (index < 0 || index >= s.lines) {
        *row = -1;
        return "";
    }
    *row = s.line_row[index];
    return s.line[index];
}

/* "Use selected" cannot be stood on while nothing is selected. */
static int
row_allowed(int row) {
    return row >= 0 && row < s.rows && !(s.state == ST_NO_VMU && row == s.devices && s.picked < 0);
}

int
svmu_row(void) {
    return s.phase == SVMU_ASK ? s.row : -1;
}

int
svmu_set_row(int row) {
    if (s.phase != SVMU_ASK || !row_allowed(row) || row == s.row) {
        return 0;
    }
    s.row = row;
    build_view(); /* the picker's mark depends on it */
    return 1;
}

int
svmu_move(int delta) {
    if (s.phase != SVMU_ASK || s.rows < 2) {
        return 0;
    }
    int row = s.row;
    do {
        row = (row + delta + s.rows) % s.rows;
    } while (!row_allowed(row) && row != s.row);
    return svmu_set_row(row);
}

void
svmu_accept(void) {
    if (s.phase != SVMU_ASK) {
        return;
    }
    const int row = s.row;
    switch (s.state) {
        case ST_NO_SD:
        case ST_NO_SD_BACKUP:
            if (row == 0) {
                retry_sd();
                choose_slot(1);
            } else if (s.state == ST_NO_SD) {
                row == 1 ? launch_plain() : leave();
            } else {
                row == 1 ? leave() : skip_entirely();
            }
            break;
        case ST_NO_VMU:
            if (row < s.devices) {
                s.picked = row_to_device(row);
                s.row = s.devices; /* on to "Use selected" */
                build_view();
            } else if (row == s.devices) {
                if (s.picked >= 0 && vmu_present(s.picked)) {
                    s.device = s.picked;
                    start_flow();
                }
            } else if (row == s.devices + 1) {
                leave(); /* Cancel, or skip the backup for now: LASTDISC.TXT stays, asked again at the next boot */
            } else {
                s.is_backup ? skip_entirely() : launch_plain();
            }
            break;
        case ST_FIRST_TIME:
        case ST_CORRUPT:
            if (row == 0) {
                go(ST_WIPE_CONFIRM);
            } else if (row == 1) {
                launch();
            } else if (row == 2 && s.state == ST_FIRST_TIME) {
                launch_plain();
            } else {
                leave();
            }
            break;
        case ST_WIPE_CONFIRM: row == 0 ? start_wipe() : back_from_wipe(); break;
        case ST_RESTORE_FAILED:
            switch (row) {
                case 0: start_restore_flow(); break;
                case 1: launch(); break;
                case 2: launch_plain(); break;
                default: leave(); break;
            }
            break;
        case ST_BACKUP_FAILED:
            switch (row) {
                case 0: start_backup_flow(); break;
                case 1: leave(); break;
                default: skip_entirely(); break;
            }
            break;
        case ST_SLOT_SELECT:
            if (row < NUM_SLOTS) {
                s.slot = row + 1;
                start_flow();
            } else if (row == NUM_SLOTS) {
                s.is_backup ? leave() : launch_plain();
            } else {
                s.is_backup ? skip_entirely() : leave();
            }
            break;
        case ST_LOAD_CONFIRM:
        case ST_LOAD_FAILED: row == 0 ? start_load_flow() : leave(); break;
        default: break;
    }
}

void
svmu_back(void) {
    if (s.phase != SVMU_ASK) {
        return;
    }
    if (s.state == ST_WIPE_CONFIRM) {
        back_from_wipe();
    } else {
        leave();
    }
}

void
svmu_finish(void) {
    free_buffer();
    s.phase = SVMU_OFF;
}

/* ---- The save browser (File screen: X on a card, "Load a Serial VMU save") ---- */

#define BROWSE_MAX 256

typedef struct {
    char serial[16];
    char title[40];
    int slot;
    time_t when;
    char line[64];
} browse_entry;

static browse_entry* browse;
static volatile int browse_n = -1; /* -1 while the SD card is read */
static volatile int browse_state;  /* 0 idle, 1 reading, 2 done */
#ifndef SVMU_HOST_TEST
static kthread_t* browse_thd;
#endif

static int
browse_cmp(const void* a, const void* b) {
    const browse_entry *x = a, *y = b;
    int c = strcasecmp(x->title, y->title);
    return c ? c : (x->slot - y->slot);
}

/* The game's name: the game list's, else TITLE.TXT (written at each restore), else the serial. */
static void
browse_title(const char* serial, char* out, size_t size) {
    const gd_item* g = list_find_by_product(serial);
    if (g && g->name[0]) {
        snprintf(out, size, "%s", g->name);
        return;
    }
    char path[256], text[40] = "";
    snprintf(path, sizeof(path), "%s/%s/TITLE.TXT", SAVES_DIR, serial);
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, text, sizeof(text) - 1);
        close(fd);
        text[n > 0 ? n : 0] = '\0';
        char* end = strpbrk(text, "\r\n");
        if (end) {
            *end = '\0';
        }
    }
    snprintf(out, size, "%s", text[0] ? text : serial);
}

/* Adds the images of one game's folder (SLOT1..5.VMU of the full size). */
static void
browse_folder(const char* serial, int* n) {
#ifndef SVMU_HOST_TEST
    char path[256], title[40];
    int have_title = 0;
    snprintf(path, sizeof(path), "%s/%s", SAVES_DIR, serial);
    file_t d = fs_open(path, O_RDONLY | O_DIR);
    if (d < 0) {
        return;
    }
    const dirent_t* e;
    while ((e = fs_readdir(d)) != NULL && *n < BROWSE_MAX) {
        int slot;
        char rest[8];
        if (e->size != TOTAL_SIZE || sscanf(e->name, "%*[Ss]%*[Ll]%*[Oo]%*[Tt]%d.%7s", &slot, rest) != 2 || slot < 1 || slot > NUM_SLOTS
            || strcasecmp(rest, "VMU") != 0) {
            continue;
        }
        if (!have_title) {
            browse_title(serial, title, sizeof(title));
            have_title = 1;
        }
        browse_entry* b = &browse[*n];
        snprintf(b->serial, sizeof(b->serial), "%s", serial);
        snprintf(b->title, sizeof(b->title), "%s", title);
        b->slot = slot;
        b->when = e->time;
        (*n)++;
    }
    fs_close(d);
#else
    (void)serial;
    (void)n;
#endif
}

static void*
browse_main(void* param) {
    (void)param;
    int n = 0;
#ifndef SVMU_HOST_TEST
    file_t d = fs_open(SAVES_DIR, O_RDONLY | O_DIR);
    if (d >= 0) {
        char names[BROWSE_MAX][16];
        int folders = 0;
        const dirent_t* e;
        while ((e = fs_readdir(d)) != NULL && folders < BROWSE_MAX) {
            if (e->name[0] == '.' || !(e->attr & O_DIR) || strlen(e->name) >= sizeof(names[0])) {
                continue;
            }
            snprintf(names[folders++], sizeof(names[0]), "%s", e->name);
        }
        fs_close(d); /* the folders are read after the listing: one directory open at a time on the card */
        for (int i = 0; i < folders && n < BROWSE_MAX; i++) {
            browse_folder(names[i], &n);
        }
    }
#endif
    qsort(browse, (size_t)n, sizeof(browse[0]), browse_cmp);
    for (int i = 0; i < n; i++) {
        browse_entry* b = &browse[i];
        char when[16] = "";
        struct tm* tm = b->when > 0 ? localtime(&b->when) : NULL;
        if (tm) {
            snprintf(when, sizeof(when), "%04d-%02d-%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday);
        }
        snprintf(b->line, sizeof(b->line), "%.20s  S%d  %s", b->title, b->slot, when);
    }
    browse_n = n;
    browse_state = 2;
    return NULL;
}

int
svmu_browse_start(void) {
    svmu_browse_close();
    if (!savefile_sd_available()) {
        return -1;
    }
    browse = calloc(BROWSE_MAX, sizeof(browse[0]));
    if (!browse) {
        return -1;
    }
    browse_n = -1;
    browse_state = 1;
#ifndef SVMU_HOST_TEST
    browse_thd = thd_create(0, browse_main, NULL);
    if (!browse_thd) {
        browse_main(NULL); /* no thread: read it here */
    }
#else
    browse_main(NULL);
#endif
    return 0;
}

int
svmu_browse_count(void) {
    return browse_state == 2 ? browse_n : -1;
}

const char*
svmu_browse_name(int index) {
    return browse_state == 2 && index >= 0 && index < browse_n ? browse[index].line : "";
}

void
svmu_browse_close(void) {
#ifndef SVMU_HOST_TEST
    if (browse_thd) {
        thd_join(browse_thd, NULL);
        browse_thd = NULL;
    }
#endif
    free(browse);
    browse = NULL;
    browse_n = -1;
    browse_state = 0;
}

void
svmu_begin_load(int index, int device) {
    if (svmu_browse_count() <= index || index < 0 || device < 0) {
        return;
    }
    const browse_entry* b = &browse[index];
    free_buffer();
    memset(&s, 0, sizeof(s));
    snprintf(s.serial, sizeof(s.serial), "%s", b->serial);
    snprintf(s.name, sizeof(s.name), "%s", b->title);
    s.slot = b->slot;
    s.device = device;
    s.error_block = -1;
    go(ST_LOAD_CONFIRM);
}

int
svmu_take_loaded(void) {
    int d = loaded_device;
    loaded_device = -1;
    return d;
}
