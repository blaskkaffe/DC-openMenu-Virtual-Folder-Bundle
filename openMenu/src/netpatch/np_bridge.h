/* The bridge between the network a game knows and the one that is connected.
 *
 * A game speaks to a modem (AT commands, then PPP) or to an Ethernet adapter (frames). The console may have either kind connected. Same kind on
 * both sides: bytes or frames go through as they are, nothing here is needed. Different kinds:
 *
 *   np_mg  a modem game on an Ethernet line (BBA, W5500): answers the AT commands, is the PPP server the game dials, and puts its IP packets
 *          into frames under the console's own address (the menu has it: DHCP was done before the game starts).
 *   np_eg  an Ethernet game on a dial-up line (serial cable, modem, Maple adapter's modem mode): dials, is the PPP client, and is the DHCP
 *          server and the router the game sees.
 *
 * Runs inside the game: no allocation, no library but memcpy/memmove/memset, no waiting. Nothing here is called from two places at once: the
 * driver calls it from the game's own network timer.
 */
#ifndef NP_BRIDGE_H
#define NP_BRIDGE_H

#include <stdint.h>

#define NP_MTU 1500
#define NP_RING 4096 /* bytes on their way to the game or the line; a power of two that holds a packet with every byte escaped */

typedef struct {
    uint32_t r, w;
    uint8_t d[NP_RING];
} np_ring;

int np_ring_get(np_ring* q, uint8_t* out, int max);

enum { NP_CLIENT, NP_SERVER };

typedef struct {
    np_ring* out;                                 /* where its bytes go */
    void (*ip)(void* ctx, uint8_t* packet, int n); /* an IP packet for the other side; 14 bytes before it may be written */
    void* ctx;
    uint32_t local, remote, dns[2]; /* addresses, first byte highest. A client learns local and dns; a server gives remote and dns away */
    uint32_t accm, magic, timer;    /* control characters the peer wants escaped; time of the last request */
    uint16_t len, fcs;
    uint8_t role, open, up, esc, id, rej_id, tries;
    uint8_t lcp, ipcp, pap;         /* bit 0: the peer took our request, bit 1: we took the peer's */
    uint8_t no_lcp, no_ipcp;        /* options the peer rejected */
    uint8_t ended;                  /* the peer closed the line, or never answered */
    uint8_t buf[16 + 4 + NP_MTU + 4] __attribute__((aligned(4)));
} np_ppp;

void np_ppp_init(np_ppp* p, int role, np_ring* out, void (*ip)(void*, uint8_t*, int), void* ctx);
void np_ppp_open(np_ppp* p, uint32_t now);
void np_ppp_close(np_ppp* p);
void np_ppp_byte(np_ppp* p, uint8_t c);
void np_ppp_tick(np_ppp* p, uint32_t now); /* milliseconds, any start */
int np_ppp_send(np_ppp* p, const uint8_t* packet, int n); /* 0: no room, dropped */
/* Any packet has room. The driver takes a packet from the network chip (or the game) only then: the chip's 16 KB are the queue. Taken anyway, a
 * packet may be lost, and every TCP transfer slows down. */
int np_ppp_room(const np_ppp* p);

typedef struct {
    uint32_t ip, mask, gateway, dns[2];
    uint8_t mac[6];
} np_lan;

typedef int (*np_frame_fn)(void* ctx, uint8_t* frame, int n);

/* ---- a modem game on an Ethernet line ---- */
#define NP_ARP 6
typedef struct {
    np_ppp ppp;
    np_ring to_game;
    np_lan lan;
    np_frame_fn send;
    void* ctx;
    struct {
        uint32_t ip, asked;
        uint8_t mac[6], known;
    } arp[NP_ARP];
    uint32_t now, plus_at;
    uint8_t arp_next, data, echo, verbose, n, plus;
    char line[48];
} np_mg;

void np_mg_init(np_mg* g, const np_lan* lan, np_frame_fn send, void* ctx);
void np_mg_from_game(np_mg* g, const uint8_t* d, int n);
int np_mg_to_game(np_mg* g, uint8_t* d, int max);
void np_mg_frame(np_mg* g, const uint8_t* frame, int n); /* one came from the line */
void np_mg_hangup(np_mg* g);                             /* the game let DTR go */
int np_mg_carrier(const np_mg* g);
void np_mg_tick(np_mg* g, uint32_t now);

/* ---- an Ethernet game on a dial-up line ---- */
typedef struct {
    np_ppp ppp;
    np_ring to_line;
    np_frame_fn give; /* a frame for the game; what does not fit now is lost, as on a real network */
    void* ctx;
    uint32_t now, at;
    uint8_t mac[6], have_mac, state, match, silent;
    uint8_t reply[14 + 20 + 8 + 300];
} np_eg;

void np_eg_init(np_eg* g, np_frame_fn give, void* ctx);
void np_eg_from_game(np_eg* g, const uint8_t* frame, int n);
void np_eg_line(np_eg* g, const uint8_t* d, int n); /* bytes came from the line */
int np_eg_to_line(np_eg* g, uint8_t* d, int max);
void np_eg_tick(np_eg* g, uint32_t now);

#endif
