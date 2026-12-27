/*
 * netprefs: the Internet settings and lists of this menu that 1.7.1 has no place for, kept in the tail of the favorites file (EXTENDED.SYS,
 * see favorites.h; OPENMENU.SYS is shared with 1.7.1 and must not grow). Pure logic, host-tested with test/netprefs_test.c.
 *   - the Connection setting (netsel.h), the preferred network (DCNow! or DCNet) and the network saved for single games
 *   - the ISP settings: how an adapter gets its address (console's own / DHCP / fixed) and what the modem and the serial link dial
 *   - the stars: players (by name), games (by identity hash) and events (by title hash), for the notifications
 * A change calls the hook (favorites.c saves the file at once).
 */
#pragma once

#include <stdint.h>

#define NP_MAX_BYTES 640
#define NP_GAME_NETS 40
#define NP_STAR_PLAYERS 8
#define NP_PLAYER_NAME 16
#define NP_STAR_GAMES 20
#define NP_STAR_EVENTS 10
#define NP_STAR_STATIONS 16 /* web radio */
#define NP_QUICK 6 /* quick settings */
#define NP_DIAL_LEN 16
#define NP_CHAT_LEN 21 /* an IRC nick is at most 20 characters */

/* The networks a game or the global setting can name (kept for the saved file; nothing switches networks any more). 0 as a game's value: none saved, use the global one. */
enum { NP_NET_NONE = 0, NP_NET_DCNOW = 1, NP_NET_DCNET = 2 };
/* How an adapter gets its address */
enum { NP_ISP_CONSOLE = 0, NP_ISP_DHCP = 1, NP_ISP_STATIC = 2 };

typedef struct np_isp {
    uint8_t mode;
    uint8_t ip[4], mask[4], gateway[4], dns[4];
    char number[NP_DIAL_LEN], login[NP_DIAL_LEN], password[NP_DIAL_LEN]; /* empty: DreamPi's fixed values */
} np_isp_t;

void np_reset(void);
void np_set_changed_hook(void (*hook)(void));

/* The file tail. np_pack returns the bytes written (at most NP_MAX_BYTES, 0 when room is too small); np_unpack returns 0 or -1 (then everything is at its default). */
int np_pack(uint8_t* out, int room);
int np_unpack(const uint8_t* in, int len);

int np_iface(void);
void np_set_iface(int setting);
int np_net(void);        /* the preferred network, NP_NET_DCNOW or NP_NET_DCNET */
void np_set_net(int net);

/* The network for a game: the one saved for it, else the preferred one. */
int np_game_net_saved(uint32_t hash);            /* NP_NET_NONE when none is saved */
int np_game_net(uint32_t hash);
int np_set_game_net(uint32_t hash, int net);     /* NP_NET_NONE forgets it; returns 0, or -1 when the table is full */

const np_isp_t* np_isp(void);
void np_set_isp(const np_isp_t* isp);

/* The DC99 IRC login (nick and password; the server registers a nick on its first use). Kept as typed, in the clear, like the ISP login. */
const char* np_chat_nick(void);
const char* np_chat_pass(void);
void np_set_chat(const char* nick, const char* pass);

/* Stars: a toggle returns 1 (now starred), 0 (not any more) or -1 (the list is full). */
int np_player_starred(const char* name);
int np_player_toggle(const char* name);
int np_star_player_count(void);
const char* np_star_player(int index);
int np_game_starred(uint32_t hash);
int np_game_toggle(uint32_t hash);
int np_star_game_count(void);
uint32_t np_star_game(int index);
int np_event_starred(const char* title);
int np_event_toggle(const char* title);
int np_event_starred_any(void); /* at least one event is starred */
int np_station_starred(uint32_t hash); /* web radio stations, by rl_hash() (radio_list.h) */
int np_station_toggle(uint32_t hash);
int np_star_stations(const uint32_t** hashes);
/* The web radio's visualizer: its number in radio_vis.c's list, + 128 when they change by themselves. */
int np_visualizer(void);
void np_set_visualizer(int v);
/* Minutes without input until the screensaver, 0: never. The BIOS's 10 when nothing is saved. */
int np_saver_minutes(void);
void np_set_saver_minutes(int minutes);
/* The starred settings (quick settings), by the row numbers of ui_settings.c: the number at a place (0: none), the place of a number (-1: not
 * there), and the toggle as the stars'. */
int np_quick(int index);
int np_quick_find(int id);
int np_quick_toggle(int id);
/* The controllers and memory cards that are plugged in go round the visualizers' blob (off at first). */
int np_around(void);
void np_set_around(int on);
/* The serial port's speed (serial_speed.h): the choice, 0 Auto; and the one Auto found, 0 while it has not looked. */
int np_serial_speed(void);
int np_serial_found(void);
void np_set_serial(int speed, int found);
/* The sound's rings on the water of the visualizers (off at first). */
int np_rings(void);
void np_set_rings(int on);
