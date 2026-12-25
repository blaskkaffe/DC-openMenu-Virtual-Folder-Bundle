/* sd_saves: see sd_saves.h. */
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SDS_HOST_TEST
#include <fat/fs_fat.h>
#endif

#include "sd_saves.h"

#define BLOCK 512
#define ENTRY 32 /* a directory entry, and the head of a .DCI */
#define VMI 108
#define NAME_MAX_ 64

static char where[SDS_PATH];
static int image;               /* `where` is an image, not a folder */
static uint8_t* img;            /* the image */
static struct single {
    char file[NAME_MAX_]; /* in the folder: NAME.DCI or NAME.VMI */
    uint8_t entry[ENTRY]; /* as a card's directory has it */
}* singles;
static int single_n;

static unsigned
le16(const uint8_t* p) {
    return p[0] | (unsigned)p[1] << 8;
}

static const char*
ext_of(const char* name) {
    const char* dot = strrchr(name, '.');
    return dot ? dot + 1 : "";
}

int
sds_file_kind(const char* name, long size) {
    const char* e = ext_of(name);
    if (name[0] == '.') {
        return SDS_OTHER; /* what a Mac leaves on a card (._NAME) */
    }
    if (size == SDS_IMAGE_SIZE && (!strcasecmp(e, "VMU") || !strcasecmp(e, "BIN"))) {
        return SDS_IMAGE;
    }
    if (!strcasecmp(e, "DCI") && size >= ENTRY + BLOCK && (size - ENTRY) % BLOCK == 0) {
        return SDS_SAVE;
    }
    if (!strcasecmp(e, "VMI") && size >= VMI) {
        return SDS_SAVE;
    }
    return !strcasecmp(e, "VMS") ? SDS_PART : SDS_OTHER;
}

void
sds_close(void) {
    free(img);
    free(singles);
    img = NULL;
    singles = NULL;
    single_n = 0;
    where[0] = '\0';
}

void
sds_choose(const char* path, int is_image) {
    sds_close();
    snprintf(where, sizeof(where), "%s", path);
    image = is_image;
}

int
sds_is_image(void) {
    return where[0] && image;
}

int
sds_open(void) {
    return where[0] != '\0';
}

/* `most` bytes at most from the start of a file; how many there were, -1 when it cannot be read. */
static long
read_head(const char* path, void* out, long most) {
    int fd = open(path, O_RDONLY);
    long n = 0;
    if (fd < 0) {
        return -1;
    }
    while (n < most) {
        const long k = (long)read(fd, (uint8_t*)out + n, (size_t)(most - n));
        if (k <= 0) {
            n = k < 0 ? -1 : n;
            break;
        }
        n += k;
    }
    close(fd);
    return n;
}

/* A path in the open folder; 0 if it is too long. */
static int
in_folder(const char* dir, const char* name, char out[SDS_PATH]) {
    return (size_t)snprintf(out, SDS_PATH, "%s/%s", dir, name) < SDS_PATH;
}

/* ---- images ---- */

/* The parts of the root block that are used, checked: everything lies inside the card. */
typedef struct {
    int fat, dir, dir_blocks, blocks;
} layout;

static int
layout_of(const uint8_t* card, layout* l) {
    const uint8_t* r = card + 255 * BLOCK;
    for (int i = 0; i < 16; i++) {
        if (r[i] != 0x55) {
            return -1;
        }
    }
    l->fat = (int)le16(r + 0x46);
    l->dir = (int)le16(r + 0x4A);
    l->dir_blocks = (int)le16(r + 0x4C);
    l->blocks = (int)le16(r + 0x50);
    l->blocks = l->blocks > 0 && l->blocks <= 255 ? l->blocks : 200;
    return le16(r + 0x48) == 1 && l->fat < 255 && l->dir < 255 && l->dir_blocks >= 1 && l->dir_blocks <= 20 && l->dir - l->dir_blocks + 1 >= 0 ? 0 : -1;
}

/* BCD to a number (dates of a .VMI are plain numbers, a card's are BCD) */
static uint8_t
bcd(unsigned v) {
    return (uint8_t)(v / 10 % 10 << 4 | v % 10);
}

static int
good_entry(const uint8_t* e) {
    const int blocks = (int)le16(e + 0x18);
    return (e[0] == 0x33 || e[0] == 0xCC) && blocks > 0 && blocks <= 255 && (int)le16(e + 0x1A) < blocks;
}

static void
to_file(const uint8_t* e, int first, vf_file* f) {
    memset(f, 0, sizeof(*f));
    memcpy(f->name, e + 4, 12);
    f->blocks = (int)le16(e + 0x18);
    f->is_game = e[0] == 0xCC;
    f->protect = e[1] == 0xFF;
    f->firstblk = first;
    f->hdroff = (int)le16(e + 0x1A);
    memcpy(f->time, e + 0x10, 8);
}

void
sds_look(int* shape, unsigned int* colour, int* free_blocks, int* total_blocks) {
    layout l;
    *shape = 0;
    *colour = 0xFFFFFFFFu;
    *free_blocks = *total_blocks = 0;
    if (!img || layout_of(img, &l) != 0) {
        return;
    }
    const uint8_t* r = img + 255 * BLOCK;
    *shape = (int)le16(r + 0x4E);
    if (r[0x10]) {
        *colour = (unsigned)r[0x14] << 24 | (unsigned)r[0x13] << 16 | (unsigned)r[0x12] << 8 | r[0x11];
    }
    *total_blocks = l.blocks;
    for (int i = 0; i < l.blocks; i++) {
        *free_blocks += le16(img + l.fat * BLOCK + i * 2) == 0xFFFC;
    }
}

/* ---- folders ---- */

/* A .VMI as a directory entry */
static int
entry_of_vmi(const uint8_t* v, uint8_t e[ENTRY]) {
    const unsigned mode = le16(v + 100), year = le16(v + 68);
    const uint32_t size = le16(v + 104) | (uint32_t)le16(v + 106) << 16;
    if (!size || size > 255u * BLOCK) {
        return -1;
    }
    const unsigned blocks = (size + BLOCK - 1) / BLOCK;
    memset(e, 0, ENTRY);
    e[0] = mode & 2 ? 0xCC : 0x33;
    e[1] = mode & 1 ? 0xFF : 0;
    memcpy(e + 4, v + 88, 12);
    e[0x10] = bcd(year / 100), e[0x11] = bcd(year % 100);
    for (int i = 0; i < 5; i++) {
        e[0x12 + i] = bcd(v[70 + i]); /* month, day, hour, minute, second */
    }
    e[0x17] = bcd((v[75] + 6u) % 7u); /* a .VMI's week starts on Sunday, a card's on Monday */
    e[0x18] = (uint8_t)blocks, e[0x19] = (uint8_t)(blocks >> 8);
    e[0x1A] = mode & 2 ? 1 : 0; /* a game's header is in its second block */
    return 0;
}

static int
load_single(struct single* s) {
    char path[SDS_PATH];
    uint8_t head[VMI];
    if (!in_folder(where, s->file, path)) {
        return -1;
    }
    if (!strcasecmp(ext_of(s->file), "VMI")) {
        if (read_head(path, head, VMI) != VMI || entry_of_vmi(head, s->entry) != 0) {
            return -1;
        }
    } else if (read_head(path, s->entry, ENTRY) != ENTRY) {
        return -1;
    }
    for (int i = 4; i < 16; i++) { /* a name padded with zeros: a card pads with blanks */
        s->entry[i] = s->entry[i] ? s->entry[i] : ' ';
    }
    return good_entry(s->entry) ? 0 : -1;
}

static int
load_folder(void) {
    singles = calloc(VF_MAX_FILES, sizeof(*singles));
    DIR* d = singles ? opendir(where) : NULL;
    struct dirent* e;
    int n = 0;
    if (!d) {
        return -1;
    }
    /* the names first: one folder open at a time is all the SD card's file system is asked for */
    while (n < VF_MAX_FILES && (e = readdir(d)) != NULL) {
        const char* x = ext_of(e->d_name);
        if (e->d_name[0] != '.' && strlen(e->d_name) < NAME_MAX_ && (!strcasecmp(x, "DCI") || !strcasecmp(x, "VMI"))) {
            strcpy(singles[n++].file, e->d_name);
        }
    }
    closedir(d);
    for (int i = 0; i < n; i++) {
        if (load_single(&singles[i]) == 0) {
            if (i != single_n) {
                singles[single_n] = singles[i];
            }
            single_n++;
        }
    }
    return 0;
}

int
sds_load(void) {
    layout l;
    free(img);
    free(singles);
    img = NULL;
    singles = NULL;
    single_n = 0;
    if (!where[0]) {
        return -1;
    }
    if (!image) {
        return load_folder();
    }
    img = malloc(SDS_IMAGE_SIZE);
    if (img && read_head(where, img, SDS_IMAGE_SIZE) == SDS_IMAGE_SIZE && layout_of(img, &l) == 0) {
        return 0;
    }
    free(img);
    img = NULL;
    return -1;
}

int
sds_list(vf_file* out, int max) {
    layout l;
    int n = 0;
    for (int i = 0; i < single_n && n < max; i++) {
        to_file(singles[i].entry, i, &out[n++]);
    }
    if (img && layout_of(img, &l) == 0) {
        for (int i = 0; i < l.dir_blocks * (BLOCK / ENTRY) && n < max; i++) { /* the directory runs downwards */
            const uint8_t* e = img + (l.dir - i / (BLOCK / ENTRY)) * BLOCK + i % (BLOCK / ENTRY) * ENTRY;
            if (good_entry(e)) {
                to_file(e, (int)le16(e + 2), &out[n++]);
            }
        }
    }
    return n;
}

static int
read_image_file(const vf_file* f, uint8_t* out) {
    layout l;
    int b = f->firstblk;
    if (layout_of(img, &l) != 0) {
        return -1;
    }
    for (int i = 0; i < f->blocks; i++) {
        if (b < 0 || b >= 255) {
            return -1; /* the chain ends before the file does */
        }
        memcpy(out + i * BLOCK, img + b * BLOCK, BLOCK);
        b = (int)le16(img + l.fat * BLOCK + b * 2);
    }
    return 0;
}

/* The words of a .DCI are stored backwards */
static void
swap_words(uint8_t* p, int n) {
    for (int i = 0; i + 4 <= n; i += 4) {
        const uint8_t a = p[i], b = p[i + 1];
        p[i] = p[i + 3], p[i + 1] = p[i + 2], p[i + 2] = b, p[i + 3] = a;
    }
}

/* The .VMS of a .VMI: the same name, or the one the .VMI gives. */
static long
read_vms(const struct single* s, uint8_t* out, int size) {
    char path[SDS_PATH], name[NAME_MAX_];
    uint8_t v[VMI];
    snprintf(name, sizeof(name), "%s", s->file);
    memcpy(strrchr(name, '.') + 1, strrchr(name, '.')[1] == 'v' ? "vms" : "VMS", 3);
    long n = in_folder(where, name, path) ? read_head(path, out, size) : -1;
    if (n <= 0 && in_folder(where, s->file, path) && read_head(path, v, VMI) == VMI) {
        int k = 0;
        while (k < 8 && v[80 + k] > ' ') {
            k++;
        }
        snprintf(name, sizeof(name), "%.*s.VMS", k, (const char*)v + 80);
        n = k && in_folder(where, name, path) ? read_head(path, out, size) : -1;
    }
    return n;
}

int
sds_read(const vf_file* f, unsigned char** data, int* size) {
    const int n = f->blocks * BLOCK;
    char path[SDS_PATH];
    int ok = 0;
    if (n <= 0 || n > 255 * BLOCK) {
        return -1;
    }
    uint8_t* buf = calloc(1, (size_t)n + ENTRY);
    if (!buf) {
        return -1;
    }
    if (img) {
        ok = read_image_file(f, buf) == 0;
    } else if (f->firstblk >= 0 && f->firstblk < single_n && !strncmp((const char*)singles[f->firstblk].entry + 4, f->name, 12)) {
        const struct single* s = &singles[f->firstblk];
        if (!strcasecmp(ext_of(s->file), "VMI")) {
            const long got = read_vms(s, buf, n);
            ok = got > n - BLOCK; /* a .VMS may leave the end of its last block out */
        } else if (in_folder(where, s->file, path) && read_head(path, buf, n + ENTRY) == n + ENTRY) {
            memmove(buf, buf + ENTRY, (size_t)n);
            swap_words(buf, n);
            ok = 1;
        }
    }
    if (!ok) {
        free(buf);
        return -1;
    }
    *data = buf;
    *size = n;
    return 0;
}

static void
sync_card(void) {
#ifndef SDS_HOST_TEST
    fs_fat_sync(SDS_ROOT);
#endif
}

static int
make_folder(const char* path) {
#ifdef SDS_TEST
    (void)path;
    return 0;
#endif
    struct stat st;
    return stat(path, &st) == 0 || mkdir(path, 0755) == 0 ? 0 : -1;
}

/* 1 when the file at `path` is this save (its date does not count: a copy gets a new one), 0 when it is another one, -1 when there is none */
static int
same_save(const char* path, const uint8_t* dci, long size, uint8_t* tmp) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }
    if (st.st_size != size || read_head(path, tmp, size) != size) {
        return 0;
    }
    return !memcmp(tmp, dci, 2) && !memcmp(tmp + 4, dci + 4, 12) && !memcmp(tmp + 0x18, dci + 0x18, (size_t)size - 0x18);
}

int
sds_store(const vf_file* f, const unsigned char* data, int size) {
    char name[16], path[SDS_PATH];
    const long total = ENTRY + (long)f->blocks * BLOCK;
    int k = 0, rc = -1;
    if (f->blocks <= 0 || f->blocks > 255 || size > f->blocks * BLOCK || make_folder(SDS_ROOT "/OPENMENU") != 0 || make_folder(SDS_SAVES) != 0) {
        return -1;
    }
    uint8_t *dci = calloc(1, (size_t)total), *tmp = malloc((size_t)total);
    if (!dci || !tmp) {
        free(dci);
        free(tmp);
        return -1;
    }
    dci[0] = f->is_game ? 0xCC : 0x33;
    dci[1] = f->protect ? 0xFF : 0;
    memset(dci + 4, ' ', 12);
    memcpy(dci + 4, f->name, strnlen(f->name, 12));
    memcpy(dci + 0x10, f->time, 8);
    dci[0x18] = (uint8_t)f->blocks;
    dci[0x1A] = (uint8_t)f->hdroff;
    memcpy(dci + ENTRY, data, (size_t)size);
    swap_words(dci + ENTRY, f->blocks * BLOCK);
    for (; k < 12 && f->name[k]; k++) { /* what every file system takes */
        const char c = f->name[k];
        name[k] = (char)((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ? c : '_');
    }
    while (k && f->name[k - 1] == ' ') {
        k--;
    }
    name[k] = '\0';
    for (int i = 1; i < 100 && rc < 0; i++) {
        if (i == 1) {
            snprintf(path, sizeof(path), "%s/%s.DCI", SDS_SAVES, k ? name : "SAVE");
        } else {
            snprintf(path, sizeof(path), "%s/%s~%d.DCI", SDS_SAVES, k ? name : "SAVE", i);
        }
        const int same = same_save(path, dci, total, tmp);
        if (same == 1) {
            rc = 1;
        } else if (same < 0) {
            int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            long n = 0;
            while (fd >= 0 && n < total) {
                const long w = (long)write(fd, dci + n, (size_t)(total - n));
                if (w <= 0) {
                    break;
                }
                n += w;
            }
            const int closed = fd >= 0 ? close(fd) : -1;
            if (n == total && closed == 0) {
                rc = 0;
            } else if (fd >= 0) {
                unlink(path); /* full, or pulled out: not half a save */
            }
            sync_card();
            break;
        }
    }
    free(dci);
    free(tmp);
    return rc;
}

int
sds_delete(const vf_file* f) {
    char path[SDS_PATH];
    if (img || f->firstblk < 0 || f->firstblk >= single_n) {
        return -1;
    }
    const struct single* s = &singles[f->firstblk];
    if (strncmp((const char*)s->entry + 4, f->name, 12) || !in_folder(where, s->file, path) || unlink(path) != 0) {
        return -1;
    }
    if (!strcasecmp(ext_of(s->file), "VMI")) { /* its .VMS goes with it */
        memcpy(strrchr(path, '.') + 1, strrchr(path, '.')[1] == 'v' ? "vms" : "VMS", 3);
        unlink(path);
    }
    sync_card();
    return 0;
}

/* An SD card for the display of the card that stands for the SD card's folder of saves: the corner cut off, the contacts at the top. */
const uint8_t*
sds_picture(void) {
    static uint8_t bits[128];
    if (!bits[20 * 4 + 2]) {
        for (int y = 3; y < 29; y++) {
            for (int x = 6; x < 26; x++) {
                const int cut = (x - 6) + (y - 3) < 6, contact = y >= 5 && y < 11 && x >= 12 && x < 24 && x % 3 != 2;
                if (!cut && !contact) {
                    bits[y * 4 + x / 8] |= (uint8_t)(0x80 >> (x & 7));
                }
            }
        }
    }
    return bits;
}
