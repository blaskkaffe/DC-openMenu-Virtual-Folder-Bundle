/*
 * radio_list: the stations of the web radio, in genres. The built-in list (radio_stations.inc, about 3200 MP3 stations) was collected for
 * dcplaya's radio by enfilade; stations of your own come from an M3U file (RADIO.M3U), songs from the menu disc's MUSIC folder (MUSIC.LST,
 * written by the Card Manager: a line is file, seconds, folder, artist, title, with tabs between). Portable C, host-tested (test/radio_test.c).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define RL_NAME 48
#define RL_URL 208 /* host[:port]/path, without http:// */
#define RL_FAVORITES 0 /* the first genre: the starred stations */

typedef struct rl_station {
    char name[RL_NAME];
    char url[RL_URL]; /* a song: its path, starting with a slash */
    char by[RL_NAME]; /* a song: the artist, "" when not known */
    int seconds;      /* a song: how long it is, 0 when not known */
} rl_station;

/* The songs: the text of MUSIC.LST, which must stay, or NULL; dir: the folder their files are in, with a slash at its end
 * (a file that starts with a slash is its whole path). Before rl_init(). */
void rl_set_music(const char* text, size_t len, const char* dir);
/* Without the web (0) the list has only the favorites and the songs. */
void rl_set_web(int on);
int rl_songs(void); /* how many songs there are; their folders are the genres after Favorites */
#define rl_is_song(s) ((s)->url[0] == '/')

/* `own`: the text of an M3U file, or NULL. It is read in place and must stay. Safe to call again. Returns the number of genres, 0 without memory. */
int rl_init(const char* own, size_t own_len);
int rl_genres(void);
const char* rl_genre_name(int genre, char* out, size_t size);
int rl_count(int genre);
/* Returns 0, or -1 when there is no such station. */
int rl_get(int genre, int index, rl_station* out);
/* What a station is remembered by (its address). */
uint32_t rl_hash(const char* url);
/* The next station (dir > 0) or the one before whose name starts with another letter: for skipping through long lists. */
int rl_next_letter(int genre, int index, int dir);

/* The starred stations: their hashes (netprefs.h keeps them). Call after every change. */
void rl_set_favorites(const uint32_t* hashes, int count);

/* "http://", "/http/" (dcplaya) and what follows "<" are taken off. 0 when it is an address the player can open, -1 for https and others. */
int rl_clean_url(const char* in, size_t len, char* out, size_t size);
