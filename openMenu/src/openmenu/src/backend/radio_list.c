/* radio_list: see radio_list.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "radio_list.h"

static const char builtin[] =
#include "radio_stations.inc"
    ;

#define MAX_FOLDERS 48
#define MAX_GENRES (32 + MAX_FOLDERS)
#define MAX_SONGS 999
#define MAX_FAVORITES 32
#define MAX_OWN 500

typedef struct {
    const char* line; /* its name; ends at a tab or the end of the line */
} entry;

static entry* entries; /* the stations of all genres, one after the other */
static struct {
    const char* name;
    int first, count;
} genres[MAX_GENRES];
static int genre_n;
static int own_first, builtin_first; /* entries before own_first are songs, before builtin_first from the M3U file */
static int web_genre;                /* the first genre that needs the network */
static int web_on = 1;

static uint32_t fav_hash[MAX_FAVORITES];
static int fav_n;
static int fav_at[MAX_FAVORITES]; /* the entry of each star, -1 when the station is not in the lists any more */

static size_t
line_len(const char* s, const char* end) {
    const char* e = memchr(s, '\n', (size_t)(end - s));
    size_t n = e ? (size_t)(e - s) : (size_t)(end - s);
    return n;
}

int
rl_clean_url(const char* in, size_t len, char* out, size_t size) {
    while (len && (*in == ' ' || *in == '\t')) {
        in++, len--;
    }
    if (len > 7 && !strncasecmp(in, "http://", 7)) {
        in += 7, len -= 7;
    } else if (len > 6 && !strncmp(in, "/http/", 6)) {
        in += 6, len -= 6;
    } else if (memchr(in, ':', len) && len > 3 && strstr(in, "://") && (size_t)(strstr(in, "://") - in) < len) {
        return -1; /* https and others */
    }
    size_t n = 0;
    while (n < len && in[n] > ' ' && in[n] != '<') {
        n++;
    }
    if (!n || n >= size) {
        return -1;
    }
    memcpy(out, in, n);
    out[n] = '\0';
    return 0;
}

uint32_t
rl_hash(const char* url) { /* FNV-1a */
    uint32_t h = 2166136261u;
    for (; *url; url++) {
        h = (h ^ (uint8_t)*url) * 16777619u;
    }
    return h;
}

/* An entry of the M3U file is its address line; the name is on the #EXTINF line before it, when there is one. */
static const char* own_text;
static size_t own_size;

static void
own_name(const char* at, char* out, size_t size) {
    const char* p = at;
    if (p > own_text) {
        p--; /* the end of the line before */
        const char* e = p;
        while (p > own_text && p[-1] != '\n') {
            p--;
        }
        const char* comma = !strncmp(p, "#EXTINF", 7) ? memchr(p, ',', (size_t)(e - p)) : NULL;
        if (comma) {
            size_t n = 0;
            for (comma++; comma < e && *comma != '\r' && n + 1 < size; comma++) {
                out[n++] = (unsigned char)*comma >= 32 && (unsigned char)*comma < 127 ? *comma : '?';
            }
            out[n] = '\0';
            if (n) {
                return;
            }
        }
    }
    char url[RL_URL];
    rl_clean_url(at, line_len(at, own_text + own_size), url, sizeof(url));
    snprintf(out, size, "%.*s", RL_NAME - 1, url);
}

static const char* music_text;
static size_t music_size;
static const char* music_dir = "";

void
rl_set_music(const char* text, size_t len, const char* dir) {
    music_text = text;
    music_size = text ? len : 0;
    music_dir = dir;
}

void
rl_set_web(int on) {
    web_on = on;
}

int
rl_songs(void) {
    return own_first;
}

/* Field `n` of a line of MUSIC.LST */
static const char*
music_field(const char* line, int n, size_t* len) {
    const char *const end = music_text + music_size, *stop = line + line_len(line, end);
    if (stop > line && stop[-1] == '\r') {
        stop--;
    }
    for (;; n--) {
        const char* tab = memchr(line, '\t', (size_t)(stop - line));
        const char* e = tab ? tab : stop;
        if (!n) {
            *len = (size_t)(e - line);
            return line;
        }
        if (!tab) {
            *len = 0;
            return stop;
        }
        line = tab + 1;
    }
}

static void
music_copy(const char* line, int n, char* out, size_t size) {
    size_t len;
    const char* p = music_field(line, n, &len);
    snprintf(out, size, "%.*s", (int)(len < size ? len : size - 1), p);
}

static int
entry_get(int e, rl_station* out) {
    const char* s = entries[e].line;
    out->by[0] = '\0';
    out->seconds = 0;
    if (e < own_first) {
        char field[RL_URL];
        music_copy(s, 0, field, sizeof(field));
        snprintf(out->url, sizeof(out->url), "%s%.*s", field[0] == '/' ? "" : music_dir, RL_URL - 1, field); /* on the SD card: its whole path */
        music_copy(s, 1, field, sizeof(field));
        out->seconds = atoi(field);
        music_copy(s, 3, out->by, sizeof(out->by));
        music_copy(s, 4, out->name, sizeof(out->name));
        if (!out->name[0]) {
            music_copy(s, 0, out->name, sizeof(out->name));
        }
        return 0;
    }
    if (e < builtin_first) {
        own_name(s, out->name, sizeof(out->name));
        return rl_clean_url(s, line_len(s, own_text + own_size), out->url, sizeof(out->url));
    }
    const char* tab = strchr(s, '\t');
    const char* end = strchr(tab, '\n');
    snprintf(out->name, sizeof(out->name), "%.*s", (int)(tab - s), s);
    snprintf(out->url, sizeof(out->url), "%.*s", (int)(end - tab - 1), tab + 1);
    return 0;
}

static void
find_favorites(void) {
    rl_station s;
    int left = fav_n;
    for (int i = 0; i < fav_n; i++) {
        fav_at[i] = -1;
    }
    for (int e = 0; genre_n && left > 0 && e < genres[genre_n - 1].first + genres[genre_n - 1].count; e++) {
        if (entry_get(e, &s) != 0) {
            continue;
        }
        const uint32_t h = rl_hash(s.url);
        for (int i = 0; i < fav_n; i++) {
            if (fav_at[i] < 0 && fav_hash[i] == h) {
                fav_at[i] = e;
                left--;
            }
        }
    }
    int n = 0; /* the ones that are found, in the order they were starred */
    for (int i = 0; i < fav_n; i++) {
        if (fav_at[i] >= 0) {
            fav_at[n++] = fav_at[i];
        }
    }
    genres[RL_FAVORITES].count = n;
}

int
rl_init(const char* own, size_t own_len) {
    const char* end = builtin + sizeof(builtin) - 1;
    int n = 0;
    free(entries);
    entries = NULL;
    genre_n = 0;
    own_text = own;
    own_size = own ? own_len : 0;
    for (const char* p = builtin; p < end; p++) {
        n += *p == '\n';
    }
    entries = malloc(sizeof(entry) * (size_t)(n + MAX_OWN + MAX_SONGS));
    if (!entries) {
        return 0;
    }
    genres[genre_n].name = "Favorites";
    genres[genre_n].first = genres[genre_n].count = 0;
    genre_n++;
    n = 0;
    /* the songs, a genre for each folder (they come sorted by it); too many folders: the last one takes the rest */
    for (const char* p = music_text; p && p < music_text + music_size && n < MAX_SONGS;) {
        const size_t len = line_len(p, music_text + music_size);
        size_t file, dir, was = 0;
        music_field(p, 0, &file);
        if (file && *p != '#') {
            const char* d = music_field(p, 2, &dir);
            const char* old = n ? music_field(entries[genres[genre_n - 1].first].line, 2, &was) : NULL;
            if (!n || ((was != dir || memcmp(old, d, dir)) && genre_n < MAX_FOLDERS)) {
                genres[genre_n].name = dir ? d : "My music";
                genres[genre_n].first = n;
                genres[genre_n++].count = 0;
            }
            entries[n++].line = p;
            genres[genre_n - 1].count++;
        }
        p += len + 1;
    }
    own_first = n;
    web_genre = genre_n;
    char url[RL_URL];
    for (const char* p = own; p && p < own + own_len && n < own_first + MAX_OWN;) {
        const size_t len = line_len(p, own + own_len);
        if (len && *p != '#' && rl_clean_url(p, len, url, sizeof(url)) == 0) {
            entries[n++].line = p;
        }
        p += len + 1;
    }
    if (n > own_first) {
        genres[genre_n].name = "My stations";
        genres[genre_n].first = own_first;
        genres[genre_n++].count = n - own_first;
    }
    builtin_first = n;
    for (const char* p = builtin; p < end;) {
        if (*p == 1) {
            if (genre_n == MAX_GENRES) {
                break;
            }
            genres[genre_n].name = p + 1;
            genres[genre_n].first = n;
            genres[genre_n++].count = 0;
        } else {
            entries[n++].line = p;
            genres[genre_n - 1].count++;
        }
        p += line_len(p, end) + 1;
    }
    find_favorites();
    return rl_genres();
}

int
rl_genres(void) {
    return web_on || !genre_n ? genre_n : web_genre;
}

const char*
rl_genre_name(int genre, char* out, size_t size) {
    const char* s = genre >= 0 && genre < genre_n ? genres[genre].name : "";
    snprintf(out, size, "%.*s", (int)strcspn(s, "\t\r\n"), s);
    return out;
}

int
rl_count(int genre) {
    return genre >= 0 && genre < genre_n ? genres[genre].count : 0;
}

int
rl_get(int genre, int index, rl_station* out) {
    if (index < 0 || index >= rl_count(genre)) {
        return -1;
    }
    return entry_get(genre == RL_FAVORITES ? fav_at[index] : genres[genre].first + index, out);
}

int
rl_next_letter(int genre, int index, int dir) {
    rl_station s;
    const int n = rl_count(genre);
    if (rl_get(genre, index, &s) != 0) {
        return index;
    }
    int c = (unsigned char)s.name[0] | 32;
    int i = index;
    if (dir > 0) {
        while (i + 1 < n && rl_get(genre, i, &s) == 0 && ((unsigned char)s.name[0] | 32) == c) {
            i++;
        }
        return i;
    }
    /* back: the first station of this letter, or, on it already, of the letter before */
    for (int pass = 0; pass < 2; pass++) {
        while (i > 0 && rl_get(genre, i - 1, &s) == 0 && ((unsigned char)s.name[0] | 32) == c) {
            i--;
        }
        if (i != index || i == 0) {
            return i;
        }
        rl_get(genre, --i, &s);
        c = (unsigned char)s.name[0] | 32;
    }
    return i;
}

void
rl_set_favorites(const uint32_t* hashes, int count) {
    fav_n = count > MAX_FAVORITES ? MAX_FAVORITES : count;
    memcpy(fav_hash, hashes, sizeof(fav_hash[0]) * (size_t)fav_n);
    if (genre_n) {
        find_favorites();
    }
}
