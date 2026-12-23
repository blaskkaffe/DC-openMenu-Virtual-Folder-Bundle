/* radio_proto: see radio_proto.h. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "radio_list.h"
#include "radio_proto.h"

int
rp_split(const char* url, char* host, size_t host_size, int* port, const char** path) {
    size_t n = strcspn(url, ":/?");
    if (!n || n >= host_size) {
        return -1;
    }
    memcpy(host, url, n);
    host[n] = '\0';
    url += n;
    *port = 80;
    if (*url == ':') {
        char* end;
        long p = strtol(url + 1, &end, 10);
        if (end == url + 1 || p < 1 || p > 65535) {
            return -1;
        }
        *port = (int)p;
        url = end;
    }
    *path = *url == '/' ? url : *url ? NULL : "/";
    return *path ? 0 : -1;
}

int
rp_request(char* out, size_t size, const char* host, int port, const char* path) {
    char at[8] = "";
    if (port != 80) {
        snprintf(at, sizeof(at), ":%d", port);
    }
    int n = snprintf(out, size, "GET %s HTTP/1.0\r\nHost: %s%s\r\nUser-Agent: openMenu\r\nAccept: audio/mpeg, */*\r\nIcy-MetaData: 1\r\nConnection: close\r\n\r\n",
                     path, host, at);
    return n > 0 && (size_t)n < size ? n : 0;
}

static int
kind_of(const char* type) {
    if (!strncasecmp(type, "audio/mpegurl", 13) || !strncasecmp(type, "audio/x-mpegurl", 15) || !strncasecmp(type, "audio/x-scpls", 13)
        || !strncasecmp(type, "audio/scpls", 11) || !strncasecmp(type, "application/pls", 15)) {
        return RP_PLAYLIST;
    }
    if (!strncasecmp(type, "application/vnd.apple.mpegurl", 29) || !strncasecmp(type, "application/x-mpegurl", 21)) {
        return RP_HLS;
    }
    if (!strncasecmp(type, "audio/aac", 9) || !strncasecmp(type, "audio/mp4", 9) || !strncasecmp(type, "audio/x-aac", 11)) {
        return RP_AAC;
    }
    if (!strncasecmp(type, "audio/ogg", 9) || !strncasecmp(type, "application/ogg", 15) || !strncasecmp(type, "audio/flac", 10)) {
        return RP_OGG;
    }
    if (!strncasecmp(type, "text/", 5) || !strncasecmp(type, "video/", 6) || !strncasecmp(type, "image/", 6)
        || !strncasecmp(type, "application/json", 16)) {
        return RP_OTHER;
    }
    return RP_MP3;
}

/* Printable text the BIOS font has; UTF-8 letters it has (Latin-1) become one character, others a "?". */
static void
clean_text(const char* in, size_t len, char* out, size_t size) {
    size_t n = 0;
    for (size_t i = 0; i < len && n + 1 < size; i++) {
        const unsigned char c = (unsigned char)in[i];
        if (c < 32 || c == 127) {
            continue;
        }
        if (c < 0x80) {
            out[n++] = (char)c;
        } else if ((c == 0xC2 || c == 0xC3) && i + 1 < len && ((unsigned char)in[i + 1] & 0xC0) == 0x80) {
            const unsigned char d = (unsigned char)(((c & 3) << 6) | ((unsigned char)in[++i] & 0x3F));
            if (d >= 160) {
                out[n++] = (char)d;
            }
        } else if (c >= 0xE0 && i + 2 < len && ((unsigned char)in[i + 1] & 0xC0) == 0x80 && ((unsigned char)in[i + 2] & 0xC0) == 0x80) {
            const unsigned d = (c & 15u) << 12 | ((unsigned char)in[i + 1] & 0x3Fu) << 6 | ((unsigned char)in[i + 2] & 0x3Fu);
            out[n++] = d == 0x2018 || d == 0x2019 ? '\'' : d == 0x201C || d == 0x201D ? '"' : d == 0x2013 || d == 0x2014 ? '-' : '?';
            i += c >= 0xF0 ? 3 : 2;
        } else if (c >= 0xC4 && c < 0xE0 && i + 1 < len && ((unsigned char)in[i + 1] & 0xC0) == 0x80) {
            out[n++] = '?';
            i++;
        } else if (c >= 160) {
            out[n++] = (char)c; /* Latin-1 already */
        }
    }
    while (n && out[n - 1] == ' ') {
        n--;
    }
    out[n] = '\0';
}

int
rp_parse(const char* data, size_t len, rp_answer* a) {
    memset(a, 0, sizeof(*a));
    if (len >= 4 && strncmp(data, "HTTP", 4) && strncmp(data, "ICY ", 4)) {
        return -1;
    }
    size_t end = 0;
    for (size_t i = 0; i + 1 < len; i++) {
        if (data[i] == '\n' && (data[i + 1] == '\n' || (i + 2 < len && data[i + 1] == '\r' && data[i + 2] == '\n'))) {
            end = i + (data[i + 1] == '\n' ? 2 : 3);
            break;
        }
    }
    if (!end) {
        return 0;
    }
    int first = 1;
    for (size_t at = 0; at < end;) {
        size_t n = 0;
        while (at + n < end && data[at + n] != '\n') {
            n++;
        }
        char line[320];
        size_t k = n && data[at + n - 1] == '\r' ? n - 1 : n;
        k = k < sizeof(line) - 1 ? k : sizeof(line) - 1;
        memcpy(line, data + at, k);
        line[k] = '\0';
        at += n + 1;
        if (first) {
            first = 0;
            const char* sp = strchr(line, ' ');
            a->code = sp ? atoi(sp + 1) : 0;
            continue;
        }
        char* v = strchr(line, ':');
        if (!v) {
            continue;
        }
        *v++ = '\0';
        while (*v == ' ') {
            v++;
        }
        if (!strcasecmp(line, "content-type")) {
            a->kind = kind_of(v);
        } else if (!strcasecmp(line, "icy-metaint")) {
            a->metaint = atoi(v) > 0 ? atoi(v) : 0;
        } else if (!strcasecmp(line, "icy-br")) {
            a->kbps = atoi(v);
        } else if (!strcasecmp(line, "icy-name")) {
            clean_text(v, strlen(v), a->name, sizeof(a->name));
        } else if (!strcasecmp(line, "location")) {
            snprintf(a->location, sizeof(a->location), "%s", v);
        } else if (!strcasecmp(line, "transfer-encoding")) {
            a->chunked = !strncasecmp(v, "chunked", 7);
        }
    }
    return (int)end;
}

int
rp_redirect(const char* url, const char* location, char* out, size_t size) {
    if (location[0] == '/' && location[1] == '/') {
        return rl_clean_url(location + 2, strlen(location + 2), out, size);
    }
    if (location[0] == '/') {
        int n = snprintf(out, size, "%.*s%s", (int)strcspn(url, "/?"), url, location);
        return n > 0 && (size_t)n < size ? 0 : -1;
    }
    return strncasecmp(location, "http://", 7) ? -1 : rl_clean_url(location, strlen(location), out, size);
}

int
rp_playlist(const char* text, size_t len, char* out, size_t size) {
    for (size_t at = 0; at < len;) {
        size_t n = 0;
        while (at + n < len && text[at + n] != '\n') {
            n++;
        }
        const char* line = text + at;
        size_t k = n;
        if (k > 5 && !strncasecmp(line, "file", 4)) { /* PLS: File1=http://... */
            const char* eq = memchr(line, '=', k);
            if (eq) {
                k -= (size_t)(eq + 1 - line);
                line = eq + 1;
            }
        }
        if (k > 7 && !strncasecmp(line, "http://", 7) && rl_clean_url(line, k, out, size) == 0) {
            return 0;
        }
        at += n + 1;
    }
    return -1;
}

void
rp_body_init(rp_body* b, const rp_answer* a) {
    memset(b, 0, sizeof(*b));
    b->metaint = b->until_meta = a->metaint;
    b->chunked = a->chunked;
}

static void
take_title(rp_body* b) {
    b->meta[b->meta_len < (int)sizeof(b->meta) ? b->meta_len : (int)sizeof(b->meta) - 1] = '\0';
    char* s = strstr(b->meta, "StreamTitle='");
    if (!s) {
        return;
    }
    s += 13;
    char* e = strstr(s, "';"); /* a title may hold a ' of its own */
    if (!e) {
        e = strrchr(s, '\'');
    }
    clean_text(s, e ? (size_t)(e - s) : strlen(s), b->title, sizeof(b->title));
    b->title_gen++;
}

/* Titles out: `n` bytes of the stream at `in`, the music goes to `out` (at or before `in`). */
static int
take_meta(rp_body* b, const uint8_t* in, int n, uint8_t* out) {
    if (!b->metaint) {
        memmove(out, in, (size_t)n);
        return n;
    }
    int o = 0;
    while (n > 0) {
        if (b->meta_left > 0) {
            int k = n < b->meta_left ? n : b->meta_left;
            int room = (int)sizeof(b->meta) - 1 - b->meta_len;
            if (room > 0) {
                memcpy(b->meta + b->meta_len, in, (size_t)(k < room ? k : room));
                b->meta_len += k < room ? k : room;
            }
            in += k, n -= k;
            b->meta_left -= k;
            if (!b->meta_left) {
                take_title(b);
            }
        } else if (b->until_meta > 0) {
            int k = n < b->until_meta ? n : b->until_meta;
            memmove(out + o, in, (size_t)k);
            o += k, in += k, n -= k;
            b->until_meta -= k;
        } else { /* the length of the title block, in 16 bytes; mostly 0 */
            b->meta_left = *in++ * 16;
            n--;
            b->meta_len = 0;
            b->until_meta = b->metaint;
        }
    }
    return o;
}

int
rp_body_feed(rp_body* b, uint8_t* data, int n) {
    if (!b->chunked) {
        return take_meta(b, data, n, data);
    }
    int o = 0, i = 0;
    while (i < n && !b->ended) {
        if (b->chunk_state == 1) { /* in a chunk */
            int k = n - i < b->chunk_left ? n - i : b->chunk_left;
            o += take_meta(b, data + i, k, data + o);
            i += k;
            b->chunk_left -= k;
            if (!b->chunk_left) {
                b->chunk_state = 2;
            }
            continue;
        }
        const int c = data[i++];
        if (b->chunk_state == 2) { /* the line end after a chunk */
            b->chunk_state = c == '\n' ? 0 : 2;
        } else if (c == '\n') { /* the end of a size line */
            b->chunk_state = 1;
            b->ended = b->chunk_left == 0;
        } else if (b->chunk_state == 0 && isxdigit(c)) {
            b->chunk_left = b->chunk_left * 16 + (c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
        } else if (c == ';') {
            b->chunk_state = 3; /* a comment up to the end of the line */
        }
    }
    return o;
}
