/* music_sd: see music_sd.h. */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "music_sd.h"
#include "radio_list.h"

#define FOLDERS 40
#define NAME 128

typedef struct {
    char *text;
    size_t n, size;
    int songs;
} out_text;

static int
cmp(const void* a, const void* b) {
    return strcasecmp(*(char* const*)a, *(char* const*)b);
}

static int
add(out_text* o, const char* line) {
    const size_t n = strlen(line);
    if (o->n + n + 1 > o->size) {
        char* t = realloc(o->text, (o->size + n) * 2 + 4096);
        if (!t) {
            return -1;
        }
        o->text = t;
        o->size = (o->size + n) * 2 + 4096;
    }
    memcpy(o->text + o->n, line, n + 1);
    o->n += n;
    return 0;
}

/* The names in a folder: its MP3s, and its folders when `dirs` is given. Sorted, as the card has them in any order. */
static char**
names_in(const char* path, int* count, char** dirs, int* dir_n) {
    char** names = calloc(MSD_MOST, sizeof(*names));
    DIR* d = names ? opendir(path) : NULL;
    struct dirent* e;
    *count = 0;
    while (d && *count < MSD_MOST && (e = readdir(d)) != NULL) {
        const char* dot = strrchr(e->d_name, '.');
        if (e->d_name[0] == '.' || strlen(e->d_name) >= NAME || strpbrk(e->d_name, "\t\r\n")) {
            continue;
        }
        if (e->d_type == DT_DIR) {
            if (dirs && *dir_n < FOLDERS && (dirs[*dir_n] = strdup(e->d_name)) != NULL) {
                (*dir_n)++;
            }
        } else if (dot && !strcasecmp(dot, ".mp3") && (names[*count] = strdup(e->d_name)) != NULL) {
            (*count)++;
        }
    }
    if (d) {
        closedir(d);
    }
    if (names) {
        qsort(names, (size_t)*count, sizeof(*names), cmp);
    }
    return names;
}

/* "03 - Artist - Title.mp3": the track number goes, what is before " - " is the artist. */
static void
add_song(out_text* o, const char* folder_path, const char* folder, const char* file) {
    char line[RL_URL + 2 * NAME + 64], name[NAME];
    const char *p = name, *q = name;
    snprintf(name, sizeof(name), "%s", file);
    *strrchr(name, '.') = '\0';
    for (char* c = name; *c; c++) {
        *c = *c == '_' ? ' ' : *c;
    }
    while (isdigit((unsigned char)*q) && q - p < 3) {
        q++;
    }
    if (q > p && strchr(" .-", *q) && *q) { /* a number at the start with something after it */
        while (*q && strchr(" .-", *q)) {
            q++;
        }
        p = *q ? q : p;
    }
    char* dash = strstr(p, " - ");
    if (dash) {
        *dash = '\0';
    }
    if (strlen(folder_path) + strlen(file) + 1 < RL_URL) {
        snprintf(line, sizeof(line), "%s/%s\t0\t%s\t%s\t%s\n", folder_path, file, folder, dash ? p : "", dash ? dash + 3 : p);
        o->songs += add(o, line) == 0;
    }
}

static void
add_folder(out_text* o, const char* path, const char* folder, char** dirs, int* dir_n) {
    int n;
    char** names = names_in(path, &n, dirs, dir_n);
    for (int i = 0; i < n; i++) {
        if (o->songs < MSD_MOST) {
            add_song(o, path, folder, names[i]);
        }
        free(names[i]);
    }
    free(names);
}

char*
msd_list(const char* root, const char* head, size_t* len) {
    out_text o = {NULL, 0, 0, 0};
    char* dirs[FOLDERS];
    int dir_n = 0;
    char path[RL_URL];
    if (head && (add(&o, head) != 0 || (o.n && o.text[o.n - 1] != '\n' && add(&o, "\n") != 0))) {
        free(o.text);
        return NULL;
    }
    add_folder(&o, root, "SD card", dirs, &dir_n);
    qsort(dirs, (size_t)dir_n, sizeof(dirs[0]), cmp);
    for (int i = 0; i < dir_n; i++) {
        if ((size_t)snprintf(path, sizeof(path), "%s/%s", root, dirs[i]) < sizeof(path)) {
            add_folder(&o, path, dirs[i], NULL, NULL);
        }
        free(dirs[i]);
    }
    *len = o.n;
    return o.text;
}
