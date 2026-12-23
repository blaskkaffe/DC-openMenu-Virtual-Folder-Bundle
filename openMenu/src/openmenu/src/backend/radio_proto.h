/*
 * radio_proto: what an internet radio server says, without the network: the address, the answer's header (HTTP and "ICY 200 OK"), chunked
 * transfer, the song titles between the music, and playlists that only name the real address. Portable C, host-tested (test/radio_test.c).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* "host[:port]/path" into its parts; the path is "/" when there is none. 0, or -1 when a part is missing or too long. */
int rp_split(const char* url, char* host, size_t host_size, int* port, const char** path);
/* The request. Returns its length, 0 when it does not fit. */
int rp_request(char* out, size_t size, const char* host, int port, const char* path);

enum { RP_MP3, RP_PLAYLIST, RP_AAC, RP_OGG, RP_HLS, RP_OTHER };

typedef struct rp_answer {
    int code;     /* 200, 302, ... 0 when it is no answer of a radio or web server */
    int kind;     /* RP_*, by the content type (unknown counts as MP3: many servers do not say) */
    int metaint;  /* bytes of music between two titles, 0 = none are sent */
    int kbps;     /* icy-br, 0 = not said */
    int chunked;
    char name[64];      /* icy-name */
    char location[256]; /* of a redirect, as sent */
} rp_answer;

/* The header in `data`: returns its length with the empty line, 0 while the empty line has not come yet, -1 when it is no header. */
int rp_parse(const char* data, size_t len, rp_answer* a);

/* A redirect's address, relative to `url` when it has no host. 0, -1 when it is https (or no address), into `out`. */
int rp_redirect(const char* url, const char* location, char* out, size_t size);
/* The first address in an M3U or PLS playlist. 0 or -1. */
int rp_playlist(const char* text, size_t len, char* out, size_t size);

/* The body: takes the chunk sizes and titles out. */
typedef struct rp_body {
    int metaint, until_meta;
    int meta_left;
    int chunked, chunk_left, chunk_state;
    char meta[512]; /* the title block being received */
    int meta_len;
    char title[128];
    int title_gen; /* counts the titles received */
    int ended;     /* the server sent the last chunk */
} rp_body;
void rp_body_init(rp_body* b, const rp_answer* a);
/* `n` bytes received, in place: returns how many bytes of music are at the start of `data` then. */
int rp_body_feed(rp_body* b, uint8_t* data, int n);
