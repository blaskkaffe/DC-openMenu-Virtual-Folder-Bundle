/* serial_vmu: see serial_vmu.h. */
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
#define SVMU_SD "/sd"
#define SVMU_EMPTY_VMU "/cd/EMPTY.VMU" /* a BIOS-formatted blank card, on the menu disc */
#endif

#define BLOCKS 256
#define BLOCK_SIZE 512
#define TOTAL_SIZE (BLOCKS * BLOCK_SIZE)
#define SAVES_DIR SVMU_SD "/OPENMENU/SAVES"
#define LASTDISC SVMU_SD "/OPENMENU/LASTDISC.TXT"
#define NUM_SLOTS 5
#define MAX_CHOICES 8

enum { ASK_NONE, ASK_NO_SD, ASK_NO_VMU, ASK_FIRST_TIME, ASK_CORRUPT, ASK_WIPE, ASK_RESTORE_FAILED, ASK_BACKUP_FAILED,
       ASK_BACKUP_NO_VMU, ASK_PENDING, ASK_SLOT, ASK_LOAD_CONFIRM, ASK_LOAD_FAILED };
enum { ACT_CANCEL, ACT_PLAIN, ACT_ASIS, ACT_WIPE_ASK, ACT_WIPE, ACT_RETRY, ACT_SKIP, ACT_DISCARD, ACT_BACK, ACT_BACKUP_NOW,
       ACT_OVERWRITE, ACT_LOAD, ACT_SLOT_1 /* ... ACT_SLOT_1 + 4 */ };
enum { MODE_RESTORE, MODE_BACKUP, MODE_WIPE, MODE_LOAD };

static struct {
    svmu_phase phase;
    int mode;
    int ask;
    int ask_return;               /* the question to go back to from "Erase the VMU?" */
    char serial[16];
    char name[128];
    const gd_item* item;
    int device;                   /* 0..7: A1 A2 B1 B2 C1 C2 D1 D2 */
    int slot;                     /* 1..5: the image of the game (SLOT<n>.VMU); 1 without Serial VMU Slots */
    int block;
    uint8_t* buffer;
    char message[48];
    int count;
    const char* text[MAX_CHOICES];
    int act[MAX_CHOICES];
    char slot_text[NUM_SLOTS][64];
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

static void
device_name(int device, char* out, size_t size) {
    snprintf(out, size, "%c%d", 'A' + device / 2, device % 2 + 1);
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

/* 0 = there and the right size, 1 = not there, 2 = the wrong size */
static int
file_status(const char* serial, int slot) {
    char path[256];
    struct stat st;
    slot_path(serial, slot, path, sizeof(path));
    if (stat(path, &st) != 0) {
        return 1;
    }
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

static int
write_image(const char* serial, int slot, const uint8_t* buf) {
    char path[256];
    if (ensure_dirs(serial) != 0) {
        return -1;
    }
    slot_path(serial, slot, path, sizeof(path));
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return -1;
    }
    ssize_t n = write(fd, buf, TOTAL_SIZE);
    close(fd);
    sync_sd();
    return n == TOTAL_SIZE ? 0 : -1;
}

static void
write_title(const char* serial, const char* title) {
    char path[256];
    if (!title[0] || ensure_dirs(serial) != 0) {
        return;
    }
    snprintf(path, sizeof(path), "%s/%s/TITLE.TXT", SAVES_DIR, serial);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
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
#else
int vmu_read_block(int device, int block, uint8_t* out);
int vmu_write_block(int device, int block, const uint8_t* in);
int vmu_present(int device);
#endif

/* ---- The questions ---- */

static void
set_ask(int kind, const char* message, int n, const char* t0, int a0, const char* t1, int a1, const char* t2, int a2,
        const char* t3, int a3) {
    s.phase = SVMU_ASK;
    s.ask = kind;
    snprintf(s.message, sizeof(s.message), "%s", message);
    s.count = n;
    s.text[0] = t0; s.act[0] = a0;
    s.text[1] = t1; s.act[1] = a1;
    s.text[2] = t2; s.act[2] = a2;
    s.text[3] = t3; s.act[3] = a3;
}

static void
free_buffer(void) {
    free(s.buffer);
    s.buffer = NULL;
}

static void
ask(int kind) {
    char dev[8];
    char msg[48];
    device_name(s.device, dev, sizeof(dev));
    free_buffer();
    switch (kind) {
        case ASK_NO_SD:
            set_ask(kind, "Serial SD card not found", 2, "Launch without Serial VMU", ACT_PLAIN, "Cancel", ACT_CANCEL, NULL, 0, NULL, 0);
            break;
        case ASK_NO_VMU:
            snprintf(msg, sizeof(msg), "No VMU in slot %s", dev);
            set_ask(kind, msg, 2, "Launch without Serial VMU", ACT_PLAIN, "Cancel", ACT_CANCEL, NULL, 0, NULL, 0);
            break;
        case ASK_FIRST_TIME:
            set_ask(kind, "No Serial VMU for this game yet", 4, "Start with a blank VMU", ACT_WIPE_ASK, "Launch with the VMU as is",
                    ACT_ASIS, "Launch without Serial VMU", ACT_PLAIN, "Cancel", ACT_CANCEL);
            break;
        case ASK_CORRUPT:
            set_ask(kind, "The Serial VMU file is damaged", 3, "Start with a blank VMU", ACT_WIPE_ASK, "Launch with the VMU as is",
                    ACT_ASIS, "Cancel", ACT_CANCEL, NULL, 0);
            break;
        case ASK_WIPE:
            snprintf(msg, sizeof(msg), "Erase the VMU in %s?", dev);
            set_ask(kind, msg, 2, "Yes, erase it", ACT_WIPE, "No", ACT_BACK, NULL, 0, NULL, 0);
            break;
        case ASK_RESTORE_FAILED:
            set_ask(kind, "Could not restore the Serial VMU", 4, "Try again", ACT_RETRY, "Launch with the VMU as is", ACT_ASIS,
                    "Launch without Serial VMU", ACT_PLAIN, "Cancel", ACT_CANCEL);
            break;
        case ASK_BACKUP_FAILED:
            set_ask(kind, "Could not back up the VMU", 3, "Try again", ACT_RETRY, "Skip for now", ACT_SKIP, "Discard the backup",
                    ACT_DISCARD, NULL, 0);
            break;
        case ASK_PENDING:
            set_ask(kind, "The last game's VMU is not backed up", 3, "Back it up now", ACT_BACKUP_NOW, "Overwrite it", ACT_OVERWRITE,
                    "Cancel", ACT_CANCEL, NULL, 0);
            break;
        case ASK_LOAD_CONFIRM:
            snprintf(msg, sizeof(msg), "Overwrite the VMU in %s?", dev);
            set_ask(kind, msg, 2, "Yes, copy the save to it", ACT_LOAD, "No", ACT_CANCEL, NULL, 0, NULL, 0);
            break;
        case ASK_LOAD_FAILED:
            snprintf(msg, sizeof(msg), "Could not copy to the VMU in %s", dev);
            set_ask(kind, msg, 2, "Try again", ACT_RETRY, "Cancel", ACT_CANCEL, NULL, 0, NULL, 0);
            break;
        case ASK_BACKUP_NO_VMU:
            snprintf(msg, sizeof(msg), "No VMU in slot %s to back up", dev);
            set_ask(kind, msg, 3, "Try again", ACT_RETRY, "Skip for now", ACT_SKIP, "Discard the backup", ACT_DISCARD, NULL, 0);
            break;
        default: break;
    }
}

static void start_restore_flow(void);

/* The label of a slot: "Slot 2  2026-01-02 10:11", "Slot 3  EMPTY", with the custom label of SLOT<n>.TXT (1.7.1 reads it) when there is one.
 * Returns the number of slots that hold an image. */
static int
fill_slot_texts(void) {
    int used = 0;
    for (int i = 0; i < NUM_SLOTS; i++) {
        char path[256], when[40] = "EMPTY", label[32] = "";
        struct stat st;
        slot_path(s.serial, i + 1, path, sizeof(path));
        if (stat(path, &st) == 0 && st.st_size > 0) {
            used++;
            struct tm* tm = st.st_mtime > 0 ? localtime(&st.st_mtime) : NULL;
            if (tm) {
                snprintf(when, sizeof(when), "%04d-%02d-%02d %02d:%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour,
                         tm->tm_min);
            } else {
                snprintf(when, sizeof(when), "UNKNOWN");
            }
        }
        snprintf(path, sizeof(path), "%s/%s/SLOT%d.TXT", SAVES_DIR, s.serial, i + 1);
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            ssize_t n = read(fd, label, sizeof(label) - 1);
            close(fd);
            n = n > 0 ? n : 0;
            label[n] = '\0';
            char* end = strpbrk(label, "\r\n");
            if (end) {
                *end = '\0';
            }
        }
        if (label[0]) {
            snprintf(s.slot_text[i], sizeof(s.slot_text[i]), "Slot %d  %.20s", i + 1, label);
        } else {
            snprintf(s.slot_text[i], sizeof(s.slot_text[i]), "Slot %d  %s", i + 1, when);
        }
    }
    return used;
}

/* Which image of the game to start with: no question without Serial VMU Slots, or when no slot holds an image yet. */
static void
choose_slot_then_restore(void) {
    s.slot = 1;
    if (sf_serial_vmu_multislot[0] == SERIAL_VMU_MULTISLOT_ON && savefile_sd_available() && fill_slot_texts() > 0) {
        s.phase = SVMU_ASK;
        s.ask = ASK_SLOT;
        snprintf(s.message, sizeof(s.message), "Serial VMU slot");
        for (int i = 0; i < NUM_SLOTS; i++) {
            s.text[i] = s.slot_text[i];
            s.act[i] = ACT_SLOT_1 + i;
        }
        s.text[NUM_SLOTS] = "Launch without Serial VMU";
        s.act[NUM_SLOTS] = ACT_PLAIN;
        s.text[NUM_SLOTS + 1] = "Cancel";
        s.act[NUM_SLOTS + 1] = ACT_CANCEL;
        s.count = NUM_SLOTS + 2;
        return;
    }
    start_restore_flow();
}

/* ---- Flows ---- */

static void
start_restore_flow(void) {
    free_buffer();
    if (!savefile_sd_available()) {
        ask(ASK_NO_SD);
        return;
    }
    if (!vmu_present(s.device)) {
        ask(ASK_NO_VMU);
        return;
    }
    switch (file_status(s.serial, s.slot)) {
        case 1: ask(ASK_FIRST_TIME); return;
        case 2: ask(ASK_CORRUPT); return;
        default: break;
    }
    char path[256];
    slot_path(s.serial, s.slot, path, sizeof(path));
    s.buffer = malloc(TOTAL_SIZE);
    if (!s.buffer || read_image(path, s.buffer) != 0) {
        ask(ASK_RESTORE_FAILED);
        return;
    }
    s.mode = MODE_RESTORE;
    s.block = 0;
    s.phase = SVMU_BUSY;
    snprintf(s.message, sizeof(s.message), "Restoring the Serial VMU");
}

static void
start_backup_flow(void) {
    free_buffer();
    if (!savefile_sd_available()) {
        s.phase = SVMU_CLOSE; /* nothing can be done; the note stays for the next start */
        return;
    }
    if (!vmu_present(s.device)) {
        ask(ASK_BACKUP_NO_VMU);
        return;
    }
    s.buffer = malloc(TOTAL_SIZE);
    if (!s.buffer) {
        ask(ASK_BACKUP_FAILED);
        return;
    }
    s.mode = MODE_BACKUP;
    s.block = 0;
    s.phase = SVMU_BUSY;
    snprintf(s.message, sizeof(s.message), "Backing up the VMU");
}

static void
start_wipe(void) {
    free_buffer();
    s.buffer = malloc(TOTAL_SIZE);
    if (!s.buffer || read_image(SVMU_EMPTY_VMU, s.buffer) != 0) { /* the blank card image is on the menu disc */
        ask(ASK_RESTORE_FAILED);
        return;
    }
    s.mode = MODE_WIPE;
    s.block = 0;
    s.phase = SVMU_BUSY;
    snprintf(s.message, sizeof(s.message), "Erasing the VMU");
}

/* The save browser's copy: an image of the SD card onto a card, nothing started. */
static void
start_load_flow(void) {
    free_buffer();
    if (!savefile_sd_available()) {
        ask(ASK_NO_SD);
        return;
    }
    if (!vmu_present(s.device)) {
        ask(ASK_LOAD_FAILED);
        return;
    }
    char path[256];
    slot_path(s.serial, s.slot, path, sizeof(path));
    s.buffer = malloc(TOTAL_SIZE);
    if (!s.buffer || read_image(path, s.buffer) != 0) {
        ask(ASK_LOAD_FAILED);
        return;
    }
    s.mode = MODE_LOAD;
    s.block = 0;
    s.phase = SVMU_BUSY;
    snprintf(s.message, sizeof(s.message), "Copying the save to the VMU");
}

static void
go_launch(void) {
    free_buffer();
    write_lastdisc(s.serial, s.slot); /* so the next start backs the VMU up */
    write_title(s.serial, s.name);
    s.phase = SVMU_LAUNCH;
}

/* ---- Public ---- */

int
svmu_applies(const gd_item* item) {
    return item && item->product[0] && strcmp(item->type, "other") != 0 && sf_serial_vmu[0] != SERIAL_VMU_OFF;
}

void
svmu_begin_restore(const gd_item* item) {
    memset(&s, 0, sizeof(s));
    s.item = item;
    snprintf(s.serial, sizeof(s.serial), "%s", item->product);
    snprintf(s.name, sizeof(s.name), "%s", item->name);
    s.device = device_of_setting();
    /* A backup left undone (skipped at the last start) would be overwritten by this restore */
    char text[32], pending[16];
    if (savefile_sd_available() && read_lastdisc(text, sizeof(text)) && parse_lastdisc(text, pending, sizeof(pending)) > 0) {
        ask(ASK_PENDING);
        return;
    }
    choose_slot_then_restore();
}

int
svmu_begin_backup(void) {
    char text[32];
    if (sf_serial_vmu[0] == SERIAL_VMU_OFF || !savefile_sd_available() || !read_lastdisc(text, sizeof(text))) {
        return 0;
    }
    memset(&s, 0, sizeof(s));
    s.slot = parse_lastdisc(text, s.serial, sizeof(s.serial)); /* the image the game was started from gets the backup */
    const gd_item* g = list_find_by_product(s.serial);
    snprintf(s.name, sizeof(s.name), "%s", g ? g->name : "");
    s.device = device_of_setting();
    start_backup_flow();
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
    if (rc == XFER_VMU_FAILED) {
        if (s.mode == MODE_BACKUP) {
            ask(ASK_BACKUP_FAILED);
        } else if (s.mode == MODE_LOAD) {
            ask(ASK_LOAD_FAILED);
        } else if (s.mode == MODE_WIPE) {
            go_launch(); /* the wipe did not work: start anyway, as 1.7.1 */
        } else {
            ask(ASK_RESTORE_FAILED);
        }
        return;
    }
    if (s.mode == MODE_BACKUP) {
        if (rc == XFER_SD_FAILED) {
            ask(ASK_BACKUP_FAILED);
            return;
        }
        write_title(s.serial, s.name);
        free_buffer();
        clear_lastdisc();
        s.phase = SVMU_CLOSE;
    } else if (s.mode == MODE_LOAD) {
        free_buffer();
        loaded_device = s.device;
        s.phase = SVMU_CLOSE;
    } else {
        go_launch();
    }
}

#ifndef SVMU_HOST_TEST
static kthread_t* xfer_thd;
static volatile int xfer_done, xfer_rc;

static void*
xfer_main(void* param) {
    (void)param;
    int rc = XFER_OK;
    for (; s.block < BLOCKS; s.block++) { /* s.block is read by the popup for the progress */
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
    if (s.phase != SVMU_BUSY) {
        return;
    }
#ifndef SVMU_HOST_TEST
    /* The copy runs on a thread: every VMU block read or write waits for the next maple cycle (a vblank), so one block per
     * frame on the menu's thread held it to 30 fps for the 256 blocks; the 128 KB SD write at the end of a backup stalls too. */
    if (!xfer_thd && !xfer_done) {
        xfer_thd = thd_create(0, xfer_main, NULL);
        if (xfer_thd) {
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
    return (svmu_phase)s.phase;
}

const char*
svmu_title(void) {
    return "Serial VMU";
}

const char*
svmu_message(void) {
    return s.message;
}

int
svmu_progress(void) {
    return s.block * 100 / BLOCKS;
}

int
svmu_choice_count(void) {
    return s.phase == SVMU_ASK ? s.count : 0;
}

const char*
svmu_choice_text(int index) {
    return index >= 0 && index < s.count ? s.text[index] : "";
}

void
svmu_choose(int index) {
    if (s.phase != SVMU_ASK || index < 0 || index >= s.count) {
        return;
    }
    int backup = s.ask == ASK_BACKUP_FAILED || s.ask == ASK_BACKUP_NO_VMU;
    switch (s.act[index]) {
        case ACT_CANCEL: free_buffer(); s.phase = SVMU_CLOSE; break;
        case ACT_PLAIN: free_buffer(); s.phase = SVMU_LAUNCH_PLAIN; break;
        case ACT_ASIS: go_launch(); break;
        case ACT_WIPE_ASK: s.ask_return = s.ask; ask(ASK_WIPE); break;
        case ACT_WIPE: start_wipe(); break;
        case ACT_BACK: ask(s.ask_return ? s.ask_return : ASK_FIRST_TIME); break;
        case ACT_RETRY:
            if (s.ask == ASK_LOAD_FAILED) {
                start_load_flow();
            } else if (backup) {
                start_backup_flow();
            } else {
                start_restore_flow();
            }
            break;
        case ACT_LOAD: start_load_flow(); break;
        case ACT_BACKUP_NOW: { /* back the last game's VMU up first; the game is started again afterwards */
            char text[32];
            if (read_lastdisc(text, sizeof(text))) {
                s.slot = parse_lastdisc(text, s.serial, sizeof(s.serial));
                const gd_item* g = list_find_by_product(s.serial);
                snprintf(s.name, sizeof(s.name), "%s", g ? g->name : "");
                start_backup_flow();
            } else {
                s.phase = SVMU_CLOSE;
            }
            break;
        }
        case ACT_OVERWRITE:
            clear_lastdisc();
            choose_slot_then_restore();
            break;
        case ACT_SKIP: free_buffer(); s.phase = SVMU_CLOSE; break;        /* LASTDISC.TXT stays: asked again at the next start */
        case ACT_DISCARD: free_buffer(); clear_lastdisc(); s.phase = SVMU_CLOSE; break;
        default:
            if (s.act[index] >= ACT_SLOT_1 && s.act[index] < ACT_SLOT_1 + NUM_SLOTS) {
                s.slot = s.act[index] - ACT_SLOT_1 + 1;
                start_restore_flow();
            }
            break;
    }
}

void
svmu_cancel(void) {
    if (s.phase != SVMU_ASK) {
        return;
    }
    if (s.ask == ASK_WIPE) {
        svmu_choose(1); /* No */
    } else if (s.ask == ASK_BACKUP_FAILED || s.ask == ASK_BACKUP_NO_VMU) {
        svmu_choose(1); /* skip for now */
    } else {
        free_buffer();
        s.phase = SVMU_CLOSE;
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
    ask(ASK_LOAD_CONFIRM);
}

int
svmu_take_loaded(void) {
    int d = loaded_device;
    loaded_device = -1;
    return d;
}
