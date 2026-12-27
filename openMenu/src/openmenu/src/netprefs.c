/* netprefs: see netprefs.h. File tail: "NX", version 1, iface, net, isp (mode, 16 address bytes, 3 x 16 text), the game table (count, hash u32 LE + net),
 * the starred players (count, 16 bytes each), games (count, hash u32) and events (count, hash u32). */
#include <string.h>

#include "netprefs.h"

#define NP_VERSION 1

static uint8_t iface, net = NP_NET_DCNOW;
static np_isp_t isp_cfg;
static struct { uint32_t hash; uint8_t net; } game_net[NP_GAME_NETS];
static int game_net_n;
static char star_player[NP_STAR_PLAYERS][NP_PLAYER_NAME];
static int star_player_n;
static uint32_t star_game[NP_STAR_GAMES];
static int star_game_n;
static uint32_t star_event[NP_STAR_EVENTS];
static uint32_t star_station[NP_STAR_STATIONS];
static int star_station_n;
static uint8_t visualizer = 28, saver_minutes = 10, around, rings; /* what a card without a file starts with, as in the reset below */
static uint8_t serial; /* serial_speed.h: the choice, and times 16 the one Auto found */
static int star_event_n;
/* what quick settings starts with: Background, Dark mode, Sound and Serial VMU (row numbers of ui_settings.c) */
static const uint8_t quick_first[NP_QUICK] = {17, 18, 2, 29};
static uint8_t quick[NP_QUICK] = {17, 18, 2, 29};
static char chat_nick[NP_CHAT_LEN], chat_pass[NP_CHAT_LEN];
static void (*hook)(void);

static void
changed(void) {
    if (hook) {
        hook();
    }
}

void
np_reset(void) {
    iface = 0;
    net = NP_NET_DCNOW;
    memset(&isp_cfg, 0, sizeof(isp_cfg));
    game_net_n = star_player_n = star_game_n = star_event_n = star_station_n = 0;
    visualizer = 28; /* Ripples, without the rings: the BIOS's own water */
    saver_minutes = 10;
    around = 0;
    rings = 0;
    serial = 0;
    memcpy(quick, quick_first, sizeof(quick));
    memset(chat_nick, 0, sizeof(chat_nick));
    memset(chat_pass, 0, sizeof(chat_pass));
}

void
np_set_changed_hook(void (*h)(void)) {
    hook = h;
}

static uint32_t
title_hash(const char* s) { /* FNV-1a */
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h = (h ^ (uint8_t)*s) * 16777619u;
    }
    return h;
}

/* ---- the file tail ---- */

static void
put32(uint8_t* p, uint32_t v) {
    for (int b = 0; b < 4; b++) {
        p[b] = (uint8_t)(v >> (8 * b));
    }
}

static uint32_t
get32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int
np_pack(uint8_t* out, int room) {
    int n = 0;
    if (room < NP_MAX_BYTES) {
        return 0;
    }
    out[n++] = 'N';
    out[n++] = 'X';
    out[n++] = NP_VERSION;
    out[n++] = iface;
    out[n++] = net;
    out[n++] = isp_cfg.mode;
    memcpy(out + n, isp_cfg.ip, 4), n += 4;
    memcpy(out + n, isp_cfg.mask, 4), n += 4;
    memcpy(out + n, isp_cfg.gateway, 4), n += 4;
    memcpy(out + n, isp_cfg.dns, 4), n += 4;
    memcpy(out + n, isp_cfg.number, NP_DIAL_LEN), n += NP_DIAL_LEN;
    memcpy(out + n, isp_cfg.login, NP_DIAL_LEN), n += NP_DIAL_LEN;
    memcpy(out + n, isp_cfg.password, NP_DIAL_LEN), n += NP_DIAL_LEN;
    out[n++] = (uint8_t)game_net_n;
    for (int i = 0; i < game_net_n; i++) {
        put32(out + n, game_net[i].hash);
        out[n + 4] = game_net[i].net;
        n += 5;
    }
    out[n++] = (uint8_t)star_player_n;
    for (int i = 0; i < star_player_n; i++) {
        memcpy(out + n, star_player[i], NP_PLAYER_NAME), n += NP_PLAYER_NAME;
    }
    out[n++] = (uint8_t)star_game_n;
    for (int i = 0; i < star_game_n; i++) {
        put32(out + n, star_game[i]), n += 4;
    }
    out[n++] = (uint8_t)star_event_n;
    for (int i = 0; i < star_event_n; i++) {
        put32(out + n, star_event[i]), n += 4;
    }
    memcpy(out + n, chat_nick, NP_CHAT_LEN), n += NP_CHAT_LEN; /* added later: a file without it still loads */
    memcpy(out + n, chat_pass, NP_CHAT_LEN), n += NP_CHAT_LEN;
    out[n++] = (uint8_t)star_station_n; /* later still */
    for (int i = 0; i < star_station_n; i++) {
        put32(out + n, star_station[i]), n += 4;
    }
    out[n++] = visualizer; /* and later */
    out[n++] = saver_minutes;
    out[n++] = around; /* and this one: a file without it is from when Falling things was number 6 of the visualizers */
    memcpy(out + n, quick, NP_QUICK), n += NP_QUICK;
    out[n++] = rings;
    out[n++] = serial; /* 640 bytes when everything is full */
    return n;
}

int
np_unpack(const uint8_t* in, int len) {
    int n = 0;
    np_reset();
    if (len < 6 + 16 + 3 * NP_DIAL_LEN || in[0] != 'N' || in[1] != 'X' || in[2] != NP_VERSION) {
        return -1;
    }
    visualizer = 29; /* a file from before these were kept: as it was then, Ripples and tunnel with the rings */
    rings = 1;
    n = 3;
    iface = in[n++] <= 4 ? in[n - 1] : 0;
    net = in[n] == NP_NET_DCNET ? NP_NET_DCNET : NP_NET_DCNOW;
    n++;
    isp_cfg.mode = in[n] <= NP_ISP_STATIC ? in[n] : 0;
    n++;
    memcpy(isp_cfg.ip, in + n, 4), n += 4;
    memcpy(isp_cfg.mask, in + n, 4), n += 4;
    memcpy(isp_cfg.gateway, in + n, 4), n += 4;
    memcpy(isp_cfg.dns, in + n, 4), n += 4;
    memcpy(isp_cfg.number, in + n, NP_DIAL_LEN), n += NP_DIAL_LEN;
    memcpy(isp_cfg.login, in + n, NP_DIAL_LEN), n += NP_DIAL_LEN;
    memcpy(isp_cfg.password, in + n, NP_DIAL_LEN), n += NP_DIAL_LEN;
    isp_cfg.number[NP_DIAL_LEN - 1] = isp_cfg.login[NP_DIAL_LEN - 1] = isp_cfg.password[NP_DIAL_LEN - 1] = '\0';
    int count;
#define NEED(bytes) do { if (n + (bytes) > len) { goto bad; } } while (0)
    NEED(1);
    count = in[n++];
    if (count > NP_GAME_NETS) goto bad;
    NEED(count * 5);
    for (int i = 0; i < count; i++, n += 5) {
        game_net[i].hash = get32(in + n);
        game_net[i].net = in[n + 4];
    }
    game_net_n = count;
    NEED(1);
    count = in[n++];
    if (count > NP_STAR_PLAYERS) goto bad;
    NEED(count * NP_PLAYER_NAME);
    for (int i = 0; i < count; i++, n += NP_PLAYER_NAME) {
        memcpy(star_player[i], in + n, NP_PLAYER_NAME);
        star_player[i][NP_PLAYER_NAME - 1] = '\0';
    }
    star_player_n = count;
    NEED(1);
    count = in[n++];
    if (count > NP_STAR_GAMES) goto bad;
    NEED(count * 4);
    for (int i = 0; i < count; i++, n += 4) {
        star_game[i] = get32(in + n);
    }
    star_game_n = count;
    NEED(1);
    count = in[n++];
    if (count > NP_STAR_EVENTS) goto bad;
    NEED(count * 4);
    for (int i = 0; i < count; i++, n += 4) {
        star_event[i] = get32(in + n);
    }
    star_event_n = count;
    if (n + 2 * NP_CHAT_LEN <= len) {
        memcpy(chat_nick, in + n, NP_CHAT_LEN);
        memcpy(chat_pass, in + n + NP_CHAT_LEN, NP_CHAT_LEN);
        chat_nick[NP_CHAT_LEN - 1] = chat_pass[NP_CHAT_LEN - 1] = '\0';
        n += 2 * NP_CHAT_LEN;
        if (n < len && in[n] <= NP_STAR_STATIONS && n + 1 + in[n] * 4 <= len) {
            star_station_n = in[n++];
            for (int i = 0; i < star_station_n; i++, n += 4) {
                star_station[i] = get32(in + n);
            }
            const int had = n < len;
            if (had) {
                visualizer = in[n++];
            }
            if (n < len && in[n] <= 60) {
                saver_minutes = in[n++];
            }
            if (n < len) {
                around = in[n++] & 1;
                if (n + NP_QUICK <= len) {
                    memcpy(quick, in + n, NP_QUICK), n += NP_QUICK;
                    if (n < len) {
                        rings = in[n++] & 1;
                    }
                    if (n < len && (in[n] & 15) < 8 && in[n] < 0x80) {
                        serial = in[n++];
                    }
                }
            } else if ((visualizer & 127) == 5) { /* now the blob with the controllers around it */
                visualizer = (uint8_t)((visualizer & 128) | 31);
                around = 1;
            } else if ((visualizer & 127) > 5 && had) {
                visualizer--;
            }
        }
    }
    return 0;
bad:
    np_reset();
    return -1;
#undef NEED
}

/* ---- settings ---- */

int
np_iface(void) {
    return iface;
}

void
np_set_iface(int setting) {
    if (setting >= 0 && setting <= 4 && setting != iface) {
        iface = (uint8_t)setting;
        changed();
    }
}

int
np_net(void) {
    return net;
}

void
np_set_net(int n) {
    n = n == NP_NET_DCNET ? NP_NET_DCNET : NP_NET_DCNOW;
    if (n != net) {
        net = (uint8_t)n;
        changed();
    }
}

int
np_game_net_saved(uint32_t hash) {
    for (int i = 0; i < game_net_n; i++) {
        if (game_net[i].hash == hash) {
            return game_net[i].net;
        }
    }
    return NP_NET_NONE;
}

int
np_game_net(uint32_t hash) {
    int saved = np_game_net_saved(hash);
    return saved != NP_NET_NONE ? saved : net;
}

int
np_set_game_net(uint32_t hash, int n) {
    for (int i = 0; i < game_net_n; i++) {
        if (game_net[i].hash == hash) {
            if (n == NP_NET_NONE) {
                game_net[i] = game_net[--game_net_n];
            } else {
                game_net[i].net = (uint8_t)n;
            }
            changed();
            return 0;
        }
    }
    if (n == NP_NET_NONE) {
        return 0;
    }
    if (game_net_n >= NP_GAME_NETS) {
        return -1;
    }
    game_net[game_net_n].hash = hash;
    game_net[game_net_n++].net = (uint8_t)n;
    changed();
    return 0;
}

const np_isp_t*
np_isp(void) {
    return &isp_cfg;
}

void
np_set_isp(const np_isp_t* isp) {
    if (memcmp(&isp_cfg, isp, sizeof(isp_cfg)) != 0) {
        isp_cfg = *isp;
        isp_cfg.number[NP_DIAL_LEN - 1] = isp_cfg.login[NP_DIAL_LEN - 1] = isp_cfg.password[NP_DIAL_LEN - 1] = '\0';
        changed();
    }
}

const char*
np_chat_nick(void) {
    return chat_nick;
}

const char*
np_chat_pass(void) {
    return chat_pass;
}

void
np_set_chat(const char* nick, const char* pass) {
    char n[NP_CHAT_LEN] = {0}, p[NP_CHAT_LEN] = {0};
    strncpy(n, nick, NP_CHAT_LEN - 1);
    strncpy(p, pass, NP_CHAT_LEN - 1);
    if (memcmp(n, chat_nick, NP_CHAT_LEN) != 0 || memcmp(p, chat_pass, NP_CHAT_LEN) != 0) {
        memcpy(chat_nick, n, NP_CHAT_LEN);
        memcpy(chat_pass, p, NP_CHAT_LEN);
        changed();
    }
}

int
np_visualizer(void) {
    return visualizer;
}

void
np_set_visualizer(int v) {
    if (v != visualizer) {
        visualizer = (uint8_t)v;
        changed();
    }
}

int
np_saver_minutes(void) {
    return saver_minutes;
}

void
np_set_saver_minutes(int minutes) {
    if (minutes >= 0 && minutes <= 60 && minutes != saver_minutes) {
        saver_minutes = (uint8_t)minutes;
        changed();
    }
}

int
np_around(void) {
    return around;
}

void
np_set_around(int on) {
    if ((on != 0) != around) {
        around = on != 0;
        changed();
    }
}

int
np_serial_speed(void) {
    return serial & 15;
}

int
np_serial_found(void) {
    return serial >> 4;
}

void
np_set_serial(int speed, int found) {
    const uint8_t v = (uint8_t)((speed & 7) | (found & 7) << 4);
    if (v != serial) {
        serial = v;
        changed();
    }
}

int
np_rings(void) {
    return rings;
}

void
np_set_rings(int on) {
    if ((on != 0) != rings) {
        rings = on != 0;
        changed();
    }
}

/* ---- stars ---- */

static int
player_at(const char* name) {
    for (int i = 0; i < star_player_n; i++) {
        if (strncmp(star_player[i], name, NP_PLAYER_NAME - 1) == 0) {
            return i;
        }
    }
    return -1;
}

int
np_player_starred(const char* name) {
    return name && player_at(name) >= 0;
}

int
np_player_toggle(const char* name) {
    int at = name ? player_at(name) : -1;
    if (!name || !name[0]) {
        return -1;
    }
    if (at >= 0) {
        memmove(star_player[at], star_player[at + 1], (size_t)(star_player_n - at - 1) * NP_PLAYER_NAME);
        star_player_n--;
        changed();
        return 0;
    }
    if (star_player_n >= NP_STAR_PLAYERS) {
        return -1;
    }
    memset(star_player[star_player_n], 0, NP_PLAYER_NAME);
    strncpy(star_player[star_player_n++], name, NP_PLAYER_NAME - 1);
    changed();
    return 1;
}

int
np_star_player_count(void) {
    return star_player_n;
}

const char*
np_star_player(int i) {
    return i >= 0 && i < star_player_n ? star_player[i] : "";
}

static int
hash_toggle(uint32_t* list, int* count, int max, uint32_t h) {
    for (int i = 0; i < *count; i++) {
        if (list[i] == h) {
            memmove(list + i, list + i + 1, (size_t)(*count - i - 1) * sizeof(uint32_t));
            (*count)--;
            changed();
            return 0;
        }
    }
    if (*count >= max) {
        return -1;
    }
    list[(*count)++] = h;
    changed();
    return 1;
}

static int
hash_in(const uint32_t* list, int count, uint32_t h) {
    for (int i = 0; i < count; i++) {
        if (list[i] == h) {
            return 1;
        }
    }
    return 0;
}

int
np_game_starred(uint32_t hash) {
    return hash_in(star_game, star_game_n, hash);
}

int
np_game_toggle(uint32_t hash) {
    return hash_toggle(star_game, &star_game_n, NP_STAR_GAMES, hash);
}

int
np_star_game_count(void) {
    return star_game_n;
}

uint32_t
np_star_game(int i) {
    return i >= 0 && i < star_game_n ? star_game[i] : 0;
}

int
np_event_starred(const char* title) {
    return title && hash_in(star_event, star_event_n, title_hash(title));
}

int
np_event_toggle(const char* title) {
    return title ? hash_toggle(star_event, &star_event_n, NP_STAR_EVENTS, title_hash(title)) : -1;
}

int
np_event_starred_any(void) {
    return star_event_n > 0;
}

int
np_station_starred(uint32_t hash) {
    return hash_in(star_station, star_station_n, hash);
}

int
np_station_toggle(uint32_t hash) {
    return hash_toggle(star_station, &star_station_n, NP_STAR_STATIONS, hash);
}

int
np_star_stations(const uint32_t** hashes) {
    *hashes = star_station;
    return star_station_n;
}

int
np_quick(int index) {
    return index >= 0 && index < NP_QUICK ? quick[index] : 0;
}

int
np_quick_find(int id) {
    for (int i = 0; i < NP_QUICK; i++) {
        if (id > 0 && quick[i] == id) {
            return i;
        }
    }
    return -1;
}

int
np_quick_toggle(int id) {
    int at = np_quick_find(id), n = 0;
    if (id <= 0 || id > 255) {
        return -1;
    }
    while (n < NP_QUICK && quick[n]) {
        n++;
    }
    if (at >= 0) {
        memmove(quick + at, quick + at + 1, (size_t)(NP_QUICK - 1 - at));
        quick[NP_QUICK - 1] = 0;
    } else if (n < NP_QUICK) {
        quick[n] = (uint8_t)id;
    } else {
        return -1;
    }
    changed();
    return at < 0;
}
