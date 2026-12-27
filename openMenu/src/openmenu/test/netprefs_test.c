/* netprefs_test: pack / unpack of the file tail, the per-game network, the stars, the limits.
 *   gcc -Wall -Iopenmenu/src -o netprefs_test openmenu/test/netprefs_test.c openmenu/src/netprefs.c && ./netprefs_test */
#include <stdio.h>
#include <string.h>

#include "netprefs.h"

static int bad, hooked;
#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static void hook(void) { hooked++; }

int main(void) {
    CHECK(np_visualizer() == 28 && !np_rings() && !np_around() && np_saver_minutes() == 10); /* a card without a file: nothing has been read or reset */
    static uint8_t buf[NP_MAX_BYTES];
    np_reset();
    np_set_changed_hook(hook);
    CHECK(np_iface() == 0 && np_net() == NP_NET_DCNOW && np_game_net(5) == NP_NET_DCNOW);
    np_set_iface(3);
    np_set_net(NP_NET_DCNET);
    CHECK(hooked == 2 && np_iface() == 3 && np_game_net(5) == NP_NET_DCNET);
    np_set_iface(3);
    CHECK(hooked == 2); /* no change, no save */
    CHECK(np_set_game_net(5, NP_NET_DCNOW) == 0 && np_game_net(5) == NP_NET_DCNOW && np_game_net(6) == NP_NET_DCNET);
    CHECK(np_set_game_net(5, NP_NET_NONE) == 0 && np_game_net_saved(5) == NP_NET_NONE);
    for (uint32_t h = 100; h < 100 + NP_GAME_NETS; h++) CHECK(np_set_game_net(h, NP_NET_DCNOW) == 0);
    CHECK(np_set_game_net(999, NP_NET_DCNOW) == -1);
    np_isp_t isp; memset(&isp, 0, sizeof(isp));
    isp.mode = NP_ISP_STATIC; isp.ip[0] = 192; isp.ip[3] = 77; strcpy(isp.number, "5551234"); strcpy(isp.login, "me");
    np_set_isp(&isp);
    CHECK(np_player_toggle("Alice") == 1 && np_player_starred("Alice") && !np_player_starred("Bob"));
    CHECK(np_player_toggle("A very long player name here") == 1);
    CHECK(np_game_toggle(0xDEADBEEF) == 1 && np_game_starred(0xDEADBEEF));
    CHECK(np_event_toggle("DC99 Friday") == 1 && np_event_starred("DC99 Friday") && !np_event_starred("other"));
    np_set_chat("Dreamer", "throwaway");
    int n = np_pack(buf, NP_MAX_BYTES);
    CHECK(n > 0 && n <= NP_MAX_BYTES);
    CHECK(np_pack(buf, 10) == 0);
    np_reset();
    CHECK(np_iface() == 0 && !np_player_starred("Alice"));
    CHECK(np_unpack(buf, n) == 0);
    CHECK(np_iface() == 3 && np_net() == NP_NET_DCNET && np_game_net_saved(100 + 7) == NP_NET_DCNOW);
    CHECK(np_isp()->mode == NP_ISP_STATIC && np_isp()->ip[3] == 77 && strcmp(np_isp()->number, "5551234") == 0 && strcmp(np_isp()->login, "me") == 0);
    CHECK(np_player_starred("Alice") && np_star_player_count() == 2 && np_game_starred(0xDEADBEEF) && np_event_starred("DC99 Friday"));
    CHECK(!strcmp(np_chat_nick(), "Dreamer") && !strcmp(np_chat_pass(), "throwaway"));
    { /* a file from before the chat login: it still loads, the login is empty */
        CHECK(np_unpack(buf, n - 2 * NP_CHAT_LEN) == 0 && np_chat_nick()[0] == 0 && np_chat_pass()[0] == 0 && np_player_starred("Alice"));
        CHECK(np_unpack(buf, n) == 0 && !strcmp(np_chat_nick(), "Dreamer"));
        np_set_chat("A-nick-that-is-far-too-long-for-irc", "p");
        CHECK(strlen(np_chat_nick()) == NP_CHAT_LEN - 1);
        np_set_chat("Dreamer", "throwaway");
    }
    { /* the visualizer and the screensaver's time, and files from before them */
        const int keep = np_saver_minutes();
        CHECK(keep == 10 && np_visualizer() == 28);
        np_set_visualizer(5);
        np_set_saver_minutes(3);
        np_set_saver_minutes(61);
        np_set_around(1);
        np_set_rings(1);
        CHECK(np_saver_minutes() == 3);
        int m = np_pack(buf, NP_MAX_BYTES);
        CHECK(np_unpack(buf, m) == 0 && np_saver_minutes() == 3 && np_visualizer() == 5 && np_around());
        m--; /* the serial speed came last */
        CHECK(np_unpack(buf, m) == 0 && np_serial_speed() == 0 && np_rings());
        m--; /* before it the rings */
        CHECK(np_unpack(buf, m) == 0 && np_rings() && np_quick(0) == 17);
        m -= NP_QUICK; /* the quick settings came after these */
        CHECK(np_unpack(buf, m) == 0 && np_quick(0) == 17 && np_around());
        /* from before that byte: Falling things was number 5 (from 0), those after it one further */
        CHECK(np_unpack(buf, m - 1) == 0 && np_saver_minutes() == 3 && np_visualizer() == 31 && np_around());
        buf[m - 3] = 128 | 30;
        CHECK(np_unpack(buf, m - 1) == 0 && np_visualizer() == (128 | 29) && !np_around());
        CHECK(np_unpack(buf, m) == 0 && np_visualizer() == (128 | 30) && np_around());
        buf[m - 3] = 4;
        CHECK(np_unpack(buf, m - 2) == 0 && np_saver_minutes() == 10 && np_visualizer() == 4 && !np_around());
        CHECK(np_unpack(buf, m - 3) == 0 && np_saver_minutes() == 10 && np_visualizer() == 29 && !np_around());
        np_set_saver_minutes(0);
        np_set_rings(0);
        np_set_serial(3, 6);
        m = np_pack(buf, NP_MAX_BYTES);
        CHECK(np_unpack(buf, m) == 0 && np_saver_minutes() == 0 && !np_rings() && np_serial_speed() == 3 && np_serial_found() == 6);
        CHECK(np_unpack(buf, n) == 0);
    }
    { /* quick settings: four to start with, six at most, in the order they were starred */
        uint8_t q[NP_MAX_BYTES];
        CHECK(np_quick_find(17) == 0 && np_quick_find(29) == 3 && np_quick_find(0) == -1 && np_quick(4) == 0);
        CHECK(np_quick_toggle(17) == 0 && np_quick(0) == 18 && np_quick_find(17) == -1);
        CHECK(np_quick_toggle(17) == 1 && np_quick_toggle(5) == 1 && np_quick_toggle(6) == 1 && np_quick_toggle(7) == -1 && np_quick(5) == 6);
        int m = np_pack(q, NP_MAX_BYTES);
        np_reset();
        CHECK(np_unpack(q, m) == 0 && np_quick(5) == 6 && np_quick(3) == 17);
        while (np_quick(0)) np_quick_toggle(np_quick(0));
        m = np_pack(q, NP_MAX_BYTES);
        CHECK(np_unpack(q, m) == 0 && np_quick(0) == 0); /* emptied stays empty */
        np_reset();
        CHECK(np_quick(0) == 17);
    }
    np_reset();
    np_player_toggle("Alice"), np_player_toggle("Bob"), np_game_toggle(0xDEADBEEF);
    /* toggling off */
    CHECK(np_player_toggle("Alice") == 0 && !np_player_starred("Alice") && np_star_player_count() == 1);
    CHECK(np_game_toggle(0xDEADBEEF) == 0 && np_star_game_count() == 0);
    /* limits */
    for (int i = 0; i < NP_STAR_PLAYERS; i++) { char nm[8]; sprintf(nm, "p%d", i); np_player_toggle(nm); }
    CHECK(np_player_toggle("onemore") == -1);
    /* garbage and short files leave the defaults */
    CHECK(np_unpack(buf, 5) == -1 && np_iface() == 0);
    buf[0] = 'X'; CHECK(np_unpack(buf, n) == -1);
    buf[0] = 'N'; CHECK(np_unpack(buf, n - 2 - NP_QUICK - 2 * NP_CHAT_LEN - 5) == -1 && np_star_player_count() == 0); /* truncated tail */
    printf(bad ? "%d failed\n" : "netprefs ok\n", bad);
    return bad != 0;
}
