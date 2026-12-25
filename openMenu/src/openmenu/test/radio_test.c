/*
 * radio_test: the web radio's list and stream handling.
 *
 *   cd openMenu/src/openmenu
 *   gcc -std=gnu17 -Wall -Wextra -fsanitize=address,undefined -Isrc -Isrc/backend test/radio_test.c src/backend/radio_list.c src/backend/music_sd.c \
 *       src/backend/radio_proto.c src/netprefs.c -o radio_test && ./radio_test
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "netprefs.h"
#include "music_sd.h"
#include "radio_list.h"
#include "radio_proto.h"

/* the songs of the menu disc: a genre for each folder, before the stations */
static void
songs(void) {
    static const char text[] = "#MUSIC 1\n00000001.MP3\t245\t\tThe Testers\tFirst\n00000002.MP3\t\t\t\tSecond\r\n0000000A.MP3\t61\tDriving\tSomebody\tThird\n0000000B.MP3";
    rl_station s;
    char name[RL_NAME];
    const int web = rl_init(NULL, 0);
    rl_set_music(text, sizeof(text) - 1, "/cd/MUSIC/");
    assert(rl_init("http://a.example/x", 18) == web + 4 && rl_songs() == 4);
    assert(!strcmp(rl_genre_name(1, name, sizeof(name)), "My music") && rl_count(1) == 2 && !strcmp(rl_genre_name(2, name, sizeof(name)), "Driving") && rl_count(2) == 1);
    assert(!strcmp(rl_genre_name(4, name, sizeof(name)), "My stations") && rl_count(4) == 1 && rl_get(4, 0, &s) == 0 && !rl_is_song(&s) && !strcmp(s.url, "a.example/x"));
    assert(rl_get(1, 0, &s) == 0 && rl_is_song(&s) && !strcmp(s.url, "/cd/MUSIC/00000001.MP3") && !strcmp(s.name, "First") && !strcmp(s.by, "The Testers") && s.seconds == 245);
    assert(rl_get(1, 1, &s) == 0 && !strcmp(s.name, "Second") && !s.by[0] && !s.seconds);
    assert(rl_get(2, 0, &s) == 0 && !strcmp(s.name, "Third"));
    assert(rl_get(3, 0, &s) == 0 && !strcmp(s.name, "0000000B.MP3") && !strcmp(s.url, "/cd/MUSIC/0000000B.MP3")); /* a short line */
    const uint32_t star[2] = {rl_hash("a.example/x"), rl_hash("/cd/MUSIC/0000000A.MP3")};
    rl_set_favorites(star, 2);
    assert(rl_count(0) == 2 && rl_get(0, 1, &s) == 0 && !strcmp(s.name, "Third"));
    rl_set_web(0);
    assert(rl_genres() == 4);
    rl_set_web(1);
    rl_set_favorites(star, 0);
    static char many[60 * 40];
    int n = 0;
    for (int i = 0; i < 60; i++) {
        n += sprintf(many + n, "%08X.MP3\t1\tFolder %d\t\tx\n", i, i);
    }
    rl_set_music(many, (size_t)n, "/cd/MUSIC/");
    rl_init(NULL, 0);
    assert(rl_songs() == 60 && rl_count(1) == 1 && rl_count(47) == 14); /* the last one takes the rest */
    /* the MUSIC folder of an SD card, behind the disc's songs */
    if (system("rm -rf /tmp/msd_test && mkdir -p '/tmp/msd_test/Zed' /tmp/msd_test/Empty && cd /tmp/msd_test && touch '02 - The Band - A Song.mp3' '1999.mp3' ._x.mp3 note.txt Zed/B_side.MP3 'Zed/10. Alone.mp3'") == 0) {
        size_t len = 0;
        rl_station s;
        char name[RL_NAME];
        char* all = msd_list("/tmp/msd_test", "a.mp3\t61\t\tX\tFrom the disc", &len);
        rl_set_music(all, len, "/cd/MUSIC/");
        rl_init(NULL, 0);
        assert(all && strlen(all) == len && rl_songs() == 5 && rl_count(1) == 1 && rl_count(2) == 2 && rl_count(3) == 2);
        assert(!strcmp(rl_genre_name(2, name, sizeof(name)), "SD card") && !strcmp(rl_genre_name(3, name, sizeof(name)), "Zed"));
        rl_get(1, 0, &s);
        assert(!strcmp(s.url, "/cd/MUSIC/a.mp3") && s.seconds == 61);
        rl_get(2, 0, &s);
        assert(!strcmp(s.url, "/tmp/msd_test/02 - The Band - A Song.mp3") && !strcmp(s.by, "The Band") && !strcmp(s.name, "A Song") && rl_is_song(&s) && !s.seconds);
        rl_get(2, 1, &s);
        assert(!strcmp(s.name, "1999") && !s.by[0]);
        rl_get(3, 0, &s);
        assert(!strcmp(s.name, "Alone"));
        rl_get(3, 1, &s);
        assert(!strcmp(s.url, "/tmp/msd_test/Zed/B_side.MP3") && !strcmp(s.name, "B side"));
        rl_set_music(NULL, 0, "");
        rl_init(NULL, 0);
        free(all);
        all = msd_list("/tmp/msd_test/nothing", NULL, &len);
        assert(len == 0);
        free(all);
    }
    rl_set_music(NULL, 0, "");
    rl_init(NULL, 0);
    assert(rl_songs() == 0 && rl_genres() == web);
}

static void
list(void) {
    static const char own[] = "#EXTM3U\r\n#EXTINF:-1,My first\r\nhttp://a.example:8000/live\r\n\r\n/http/b.example/x.mp3<endpath><force-mp3>\r\n"
                              "https://c.example/no\r\n#EXTINF:0,Last, one\nd.example/;";
    rl_station s;
    char name[RL_NAME];
    int n = rl_init(NULL, 0);
    assert(n > 10 && !strcmp(rl_genre_name(0, name, sizeof(name)), "Favorites") && rl_count(0) == 0);
    int total = 0;
    for (int g = 1; g < n; g++) {
        assert(rl_count(g) > 0 && rl_genre_name(g, name, sizeof(name))[0]);
        for (int i = 0; i < rl_count(g); i++, total++) {
            char host[128];
            int port;
            const char* path;
            assert(rl_get(g, i, &s) == 0 && s.name[0] && rp_split(s.url, host, sizeof(host), &port, &path) == 0);
        }
    }
    printf("%d stations in %d genres\n", total, n - 1);
    assert(rl_get(1, -1, &s) && rl_get(1, rl_count(1), &s) && rl_get(n, 0, &s));

    assert(rl_init(own, sizeof(own) - 1) == n + 1 && rl_count(1) == 3 && !strcmp(rl_genre_name(1, name, sizeof(name)), "My stations"));
    rl_get(1, 0, &s);
    assert(!strcmp(s.name, "My first") && !strcmp(s.url, "a.example:8000/live"));
    rl_get(1, 1, &s);
    assert(!strcmp(s.name, "b.example/x.mp3") && !strcmp(s.url, "b.example/x.mp3"));
    rl_get(1, 2, &s);
    assert(!strcmp(s.name, "Last, one") && !strcmp(s.url, "d.example/;"));

    /* stars: the order they were given in; one that is gone is left out */
    uint32_t h[3] = {0, 12345u, rl_hash("a.example:8000/live")};
    rl_get(5, 7, &s);
    h[0] = rl_hash(s.url);
    rl_set_favorites(h, 3);
    assert(rl_count(RL_FAVORITES) == 2);
    rl_station f;
    rl_get(RL_FAVORITES, 0, &f);
    assert(!strcmp(f.url, s.url));
    rl_get(RL_FAVORITES, 1, &f);
    assert(!strcmp(f.name, "My first"));

    /* letters: down goes to a new letter each time and ends at the end; up comes back */
    for (int g = 1; g < rl_genres(); g++) {
        int i = 0, steps = 0;
        while (i < rl_count(g) - 1) {
            int k = rl_next_letter(g, i, 1);
            assert(k > i);
            i = k;
            steps++;
        }
        assert(steps < 60);
        while (i > 0) {
            int k = rl_next_letter(g, i, -1);
            assert(k < i);
            i = k;
        }
    }

    np_reset();
    for (uint32_t i = 1; i <= NP_STAR_STATIONS; i++) {
        assert(np_station_toggle(i * 77) == 1);
    }
    assert(np_station_toggle(5) == -1 && np_station_toggle(77) == 0 && !np_station_starred(77) && np_station_starred(154));
    uint8_t file[NP_MAX_BYTES];
    int len = np_pack(file, sizeof(file));
    const uint32_t* st;
    np_reset();
    assert(np_star_stations(&st) == 0 && np_unpack(file, len) == 0 && np_star_stations(&st) == NP_STAR_STATIONS - 1 && np_station_starred(154));
    assert(np_unpack(file, len - 1 - 4 * (NP_STAR_STATIONS - 1)) == 0 && np_star_stations(&st) == 0); /* a file of an earlier build */
}

static void
answers(void) {
    rp_answer a;
    static const char ok[] = "ICY 200 OK\r\nicy-name: Caf\xC3\xA9 FM\r\nicy-br:128\r\nicy-metaint:16000\r\nContent-Type: audio/mpeg\r\n\r\nMUSIC";
    assert(rp_parse(ok, sizeof(ok) - 1, &a) == (int)sizeof(ok) - 6 && a.code == 200 && a.kbps == 128 && a.metaint == 16000 && a.kind == RP_MP3);
    assert(!strcmp(a.name, "Caf\xE9 FM"));
    assert(rp_parse(ok, 40, &a) == 0 && rp_parse("<html>", 6, &a) == -1);
    static const char moved[] = "HTTP/1.1 302 Found\nlocation: http://x.example/y?z=1\n\n";
    assert(rp_parse(moved, sizeof(moved) - 1, &a) == (int)sizeof(moved) - 1 && a.code == 302);
    char out[RL_URL];
    assert(!rp_redirect("a.example:80/q", a.location, out, sizeof(out)) && !strcmp(out, "x.example/y?z=1"));
    assert(!rp_redirect("a.example:81/q", "/other", out, sizeof(out)) && !strcmp(out, "a.example:81/other"));
    assert(rp_redirect("a.example/q", "https://x.example/", out, sizeof(out)) == -1);
    static const char aac[] = "HTTP/1.0 200 OK\r\nContent-Type: audio/aacp\r\n\r\n", m3u[] = "HTTP/1.0 200 OK\r\nContent-Type: audio/x-mpegurl\r\n\r\n";
    assert(rp_parse(aac, sizeof(aac) - 1, &a) > 0 && a.kind == RP_AAC && rp_parse(m3u, sizeof(m3u) - 1, &a) > 0 && a.kind == RP_PLAYLIST);
    static const char pls[] = "[playlist]\r\nNumberOfEntries=1\r\nFile1=http://s.example:8000/;stream\r\nTitle1=x\r\n", list2[] = "#EXTM3U\nhttps://no\nhttp://yes.example/a\n";
    assert(!rp_playlist(pls, sizeof(pls) - 1, out, sizeof(out)) && !strcmp(out, "s.example:8000/;stream"));
    assert(!rp_playlist(list2, sizeof(list2) - 1, out, sizeof(out)) && !strcmp(out, "yes.example/a"));
    char host[20], req[300];
    int port;
    const char* path;
    assert(!rp_split("h.example", host, sizeof(host), &port, &path) && port == 80 && !strcmp(path, "/"));
    assert(rp_split("a-name-that-is-too-long.example/x", host, sizeof(host), &port, &path) == -1 && rp_split(":80/", host, sizeof(host), &port, &path) == -1);
    assert(rp_request(req, sizeof(req), "h", 8000, "/x") > 0 && strstr(req, "Host: h:8000\r\n") && !rp_request(req, 40, "h", 80, "/x"));
}

/* A stream with titles, whole and chunked, cut into pieces of any size: the music comes out as it went in. */
static void
body(void) {
    static uint8_t music[20000], wire[40000], chunked[60000], in[60000], got[30000];
    for (size_t i = 0; i < sizeof(music); i++) {
        music[i] = (uint8_t)rand();
    }
    int w = 0;
    for (int at = 0, k = 0; at < (int)sizeof(music); at += 1000, k++) {
        memcpy(wire + w, music + at, 1000), w += 1000;
        char t[200] = "";
        if (k % 5 == 1) {
            snprintf(t, sizeof(t), "StreamTitle='It''s %d; o'clock \xE2\x80\x93 now';StreamUrl='x';", k);
        }
        int blocks = (int)(strlen(t) + 15) / 16;
        wire[w++] = (uint8_t)blocks;
        memset(wire + w, 0, (size_t)blocks * 16);
        memcpy(wire + w, t, strlen(t)), w += blocks * 16;
    }
    int c = 0;
    for (int at = 0; at < w;) {
        int k = 1 + rand() % 3000;
        k = k < w - at ? k : w - at;
        c += sprintf((char*)chunked + c, "%X%s\r\n", k, k & 1 ? ";x=1" : "");
        memcpy(chunked + c, wire + at, (size_t)k), c += k, at += k;
        c += sprintf((char*)chunked + c, "\r\n");
    }
    c += sprintf((char*)chunked + c, "0\r\n\r\n");
    for (int run = 0; run < 400; run++) {
        rp_answer a = {0};
        a.metaint = 1000;
        a.chunked = run & 1;
        rp_body b;
        rp_body_init(&b, &a);
        memcpy(in, a.chunked ? chunked : wire, (size_t)(a.chunked ? c : w));
        int n = 0;
        for (int at = 0, all = a.chunked ? c : w; at < all;) {
            int k = 1 + rand() % (run % 10 ? 1500 : 3);
            k = k < all - at ? k : all - at;
            int m = rp_body_feed(&b, in + at, k);
            memcpy(got + n, in + at, (size_t)m), n += m, at += k;
        }
        assert(n == (int)sizeof(music) && !memcmp(got, music, sizeof(music)));
        assert(b.title_gen == 4 && !strcmp(b.title, "It''s 16; o'clock - now") && b.ended == a.chunked);
    }
}

int
main(void) {
    songs();
    list();
    answers();
    body();
    puts("radio_test ok");
    return 0;
}
