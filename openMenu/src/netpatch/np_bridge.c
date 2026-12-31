#include "np_bridge.h"

#include <string.h>

static uint32_t
get32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void
put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static uint32_t
get16(const uint8_t* p) {
    return (uint32_t)p[0] << 8 | p[1];
}
static void
put16(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

/* ---- bytes on their way ---- */
static int
ring_room(const np_ring* q) {
    return NP_RING - (int)(q->w - q->r);
}
static void
ring_put(np_ring* q, uint8_t c) {
    q->d[q->w++ & (NP_RING - 1)] = c;
}
static void
ring_text(np_ring* q, const char* s) {
    while (*s && ring_room(q)) {
        ring_put(q, (uint8_t)*s++);
    }
}
int
np_ring_get(np_ring* q, uint8_t* out, int max) {
    int n = 0;
    while (n < max && q->r != q->w) {
        out[n++] = q->d[q->r++ & (NP_RING - 1)];
    }
    return n;
}

/* ---- PPP (RFC 1661, 1662, 1332, 1334, 1877) ---- */
enum { P_IP = 0x0021, P_IPCP = 0x8021, P_LCP = 0xC021, P_PAP = 0xC023 };
enum { C_REQ = 1, C_ACK, C_NAK, C_REJ, C_TERM, C_TERM_ACK, C_CODE_REJ, C_PROTO_REJ, C_ECHO, C_ECHO_REPLY };
#define DATA 16      /* the packet begins here in buf; an Ethernet header goes in front of the IP packet in it */
#define RETRY_MS 2000
#define RETRIES 15

static uint16_t
fcs_add(uint16_t f, uint8_t c) {
    uint32_t x = (f ^ c) & 0xFF;
    x ^= x << 4 & 0xFF;
    return (uint16_t)(f >> 8 ^ x << 8 ^ x << 3 ^ x >> 4);
}
static int
escaped(uint32_t accm, uint8_t c) {
    return c == 0x7D || c == 0x7E || (c < 0x20 && accm >> c & 1);
}
static void
put_escaped(np_ring* q, uint32_t accm, uint8_t c) {
    if (escaped(accm, c)) {
        ring_put(q, 0x7D);
        c ^= 0x20;
    }
    ring_put(q, c);
}

static int
ppp_frame(np_ppp* p, uint32_t proto, const uint8_t* d, int n) {
    const uint32_t accm = proto == P_LCP ? 0xFFFFFFFFu : p->accm;
    const uint8_t head[4] = {0xFF, 0x03, (uint8_t)(proto >> 8), (uint8_t)proto};
    int need = 2 + 8 + 4 + n; /* flags, head and check with every byte escaped */
    for (int i = 0; i < n; i++) {
        need += escaped(accm, d[i]);
    }
    if (need > ring_room(p->out)) {
        return 0;
    }
    uint16_t f = 0xFFFF;
    ring_put(p->out, 0x7E);
    for (int i = 0; i < n + 4; i++) {
        const uint8_t c = i < 4 ? head[i] : d[i - 4];
        f = fcs_add(f, c);
        put_escaped(p->out, accm, c);
    }
    f ^= 0xFFFF;
    put_escaped(p->out, accm, (uint8_t)f);
    put_escaped(p->out, accm, (uint8_t)(f >> 8));
    ring_put(p->out, 0x7E);
    return 1;
}

int
np_ppp_send(np_ppp* p, const uint8_t* packet, int n) {
    return p->up && n <= NP_MTU ? ppp_frame(p, P_IP, packet, n) : 0;
}

int
np_ppp_room(const np_ppp* p) {
    return ring_room(p->out) >= 2 * NP_MTU + 14;
}

static int
option32(uint8_t* o, int type, uint32_t v) {
    o[0] = (uint8_t)type;
    o[1] = 6;
    put32(o + 2, v);
    return 6;
}

/* Our own request in the phase the line is in. */
static void
ppp_request(np_ppp* p) {
    uint8_t m[40];
    int n = 4;
    uint32_t proto = P_LCP;
    m[0] = C_REQ;
    m[1] = ++p->id;
    if (p->lcp != 3) {
        if (!(p->no_lcp & 1)) {
            n += option32(m + n, 2, 0); /* nothing needs escaping on its way to us */
        }
        if (!(p->no_lcp & 2)) {
            n += option32(m + n, 5, p->magic);
        }
        p->lcp &= 2;
    } else if (p->pap == 1) { /* DreamPi and the DC-PicoLink take any name */
        proto = P_PAP;
        memcpy(m + n, "\005dream\011dreamcast", 16);
        n += 16;
    } else {
        proto = P_IPCP;
        n += option32(m + n, 3, p->local);
        if (p->role == NP_CLIENT) {
            for (int i = 0; i < 2; i++) {
                if (!(p->no_ipcp >> i & 1)) {
                    n += option32(m + n, i ? 131 : 129, p->dns[i]);
                }
            }
        }
        p->ipcp &= 2;
    }
    put16(m + 2, (uint32_t)n);
    ppp_frame(p, proto, m, n);
    p->tries++;
}

static void
ppp_progress(np_ppp* p, uint32_t was) {
    const uint32_t is = (uint32_t)p->lcp | (uint32_t)p->ipcp << 2 | (uint32_t)p->pap << 4;
    p->up = p->lcp == 3 && p->pap != 1 && p->ipcp == 3;
    if (is != was) {
        p->tries = 0;
        if (p->lcp == 3 && (was & 3) != 3) {
            ppp_request(p); /* the next phase at once */
        } else if (p->pap == 2 && (was >> 4) == 1) {
            ppp_request(p);
        }
    }
}

/* The peer's request: rejected options first, then the ones to change, else taken as it is. */
static void
ppp_answer(np_ppp* p, uint32_t proto, uint8_t* m, int n) {
    uint8_t rej[128], nak[40];
    int nr = 4, nn = 4;
    uint32_t accm = 0xFFFFFFFFu, address = 0;
    int pap = 0;
    for (int i = 4; i < n;) {
        const uint8_t* o = m + i;
        if (n - i < 2 || o[1] < 2 || o[1] > n - i) {
            return;
        }
        const int l = o[1];
        const uint32_t v = l == 6 ? get32(o + 2) : 0;
        int bad = 0;
        i += l;
        if (proto == P_LCP) {
            if (o[0] == 2 && l == 6) {
                accm = v;
            } else if (o[0] == 3 && p->role == NP_CLIENT && l >= 4) {
                if (get16(o + 2) == P_PAP) {
                    pap = 1;
                } else if (nn + 4 <= (int)sizeof(nak)) {
                    memcpy(nak + nn, "\003\004\300\043", 4);
                    nn += 4;
                }
            } else {
                bad = !((o[0] == 1 && l == 4) || (o[0] == 5 && l == 6) || ((o[0] == 7 || o[0] == 8) && l == 2));
            }
        } else if (o[0] == 3 && l == 6) {
            address = v;
            if (p->role == NP_SERVER && v != p->remote && nn + 6 <= (int)sizeof(nak)) {
                nn += option32(nak + nn, 3, p->remote);
            }
        } else if (p->role == NP_SERVER && (o[0] == 129 || o[0] == 131) && l == 6) {
            const uint32_t dns = p->dns[o[0] == 131];
            if (!dns) {
                bad = 1;
            } else if (v != dns && nn + 6 <= (int)sizeof(nak)) {
                nn += option32(nak + nn, o[0], dns);
            }
        } else {
            bad = 1;
        }
        if (bad) {
            if (nr + l > (int)sizeof(rej)) {
                return;
            }
            memcpy(rej + nr, o, (unsigned)l);
            nr += l;
        }
    }
    uint8_t* r = m;
    const uint8_t id = m[1];
    if (nr > 4) {
        r = rej;
        n = nr;
        r[0] = C_REJ;
    } else if (nn > 4) {
        r = nak;
        n = nn;
        r[0] = C_NAK;
    } else {
        r[0] = C_ACK;
    }
    r[1] = id;
    put16(r + 2, (uint32_t)n);
    ppp_frame(p, proto, r, n);
    if (r != m) {
        return;
    }
    if (proto == P_LCP) {
        p->accm = accm;
        p->pap = (uint8_t)pap;
        p->lcp |= 2;
    } else {
        if (p->role == NP_CLIENT && address) {
            p->remote = address;
        }
        p->ipcp |= 2;
    }
}

/* What the peer says about our request. */
static void
ppp_verdict(np_ppp* p, uint32_t proto, const uint8_t* m, int n) {
    if (m[1] != p->id) {
        return;
    }
    if (m[0] == C_ACK) {
        *(proto == P_LCP ? &p->lcp : &p->ipcp) |= 1;
        return;
    }
    for (int i = 4; n - i >= 2 && m[i + 1] >= 2 && m[i + 1] <= n - i; i += m[i + 1]) {
        const int t = m[i];
        if (proto == P_LCP) {
            p->no_lcp |= t == 2 ? 1 : t == 5 && m[0] == C_REJ ? 2 : 0;
            p->magic += 0x10001;
        } else if (t == 129 || t == 131) {
            if (m[0] == C_REJ || m[i + 1] != 6) {
                p->no_ipcp |= t == 131 ? 2 : 1;
            } else {
                p->dns[t == 131] = get32(m + i + 2);
            }
        } else if (t == 3 && m[0] == C_NAK && m[i + 1] == 6 && p->role == NP_CLIENT) {
            p->local = get32(m + i + 2);
        }
    }
    if (p->tries < RETRIES) {
        ppp_request(p);
    }
}

static void
ppp_packet(np_ppp* p) {
    uint8_t* d = p->buf + DATA;
    int n = p->len - 2; /* without the check */
    if (n >= 2 && d[0] == 0xFF && d[1] == 0x03) {
        d += 2;
        n -= 2;
    }
    if (n < 1) {
        return;
    }
    uint32_t proto = d[0];
    int skip = 1;
    if (!(proto & 1)) {
        if (n < 2) {
            return;
        }
        proto = get16(d);
        skip = 2;
    }
    d += skip;
    n -= skip;

    if (proto == P_IP) {
        if (!p->up || n < 20 || n > NP_MTU) {
            return;
        }
        uint8_t* at = p->buf + DATA + 4;
        if (d != at) {
            memmove(at, d, (unsigned)n); /* a short header: the packet back to where it is aligned */
        }
        p->ip(p->ctx, at, n);
        return;
    }
    if (n < 4 || get16(d + 2) < 4 || (int)get16(d + 2) > n) {
        return;
    }
    n = (int)get16(d + 2);
    const uint32_t was = (uint32_t)p->lcp | (uint32_t)p->ipcp << 2 | (uint32_t)p->pap << 4;
    if (proto == P_PAP) {
        if (p->pap == 1 && d[0] == C_ACK) {
            p->pap = 2;
        } else if (p->pap == 1 && d[0] == C_NAK) {
            p->ended = 1;
        }
    } else if (proto == P_LCP || proto == P_IPCP) {
        if (proto == P_IPCP && p->lcp != 3) {
            return;
        }
        switch (d[0]) {
            case C_REQ:
                if (proto == P_LCP && p->lcp == 3) { /* it starts over */
                    p->lcp = p->ipcp = p->pap = p->up = 0;
                    ppp_answer(p, proto, d, n);
                    ppp_request(p);
                    return;
                }
                if (proto == P_IPCP && p->ipcp == 3) {
                    p->ipcp = 1;
                }
                ppp_answer(p, proto, d, n);
                {
                    const uint8_t us = proto == P_LCP ? p->lcp : p->ipcp;
                    const uint32_t before = proto == P_LCP ? was : was >> 2;
                    if (us == 2 && !(before & 2)) {
                        ppp_request(p); /* it was not listening yet when ours went out */
                    }
                }
                break;
            case C_ACK:
            case C_NAK:
            case C_REJ: ppp_verdict(p, proto, d, n); break;
            case C_TERM:
                d[0] = C_TERM_ACK;
                ppp_frame(p, proto, d, 4 <= n ? (put16(d + 2, 4), 4) : n);
                p->ipcp = 0;
                if (proto == P_LCP) {
                    p->open = 0;
                    p->ended = 1;
                    p->lcp = 0;
                }
                break;
            case C_ECHO:
                if (proto == P_LCP && p->lcp == 3 && n >= 8) {
                    d[0] = C_ECHO_REPLY;
                    put32(d + 4, p->no_lcp & 2 ? 0 : p->magic);
                    ppp_frame(p, proto, d, n);
                }
                break;
            default: break;
        }
    } else if (p->lcp == 3) { /* compression, IPv6 and so on: we have none of it */
        uint8_t m[6 + 60];
        const int k = n > 60 ? 60 : n;
        m[0] = C_PROTO_REJ;
        m[1] = ++p->rej_id;
        put16(m + 2, (uint32_t)k + 6);
        put16(m + 4, proto);
        memcpy(m + 6, d, (unsigned)k);
        ppp_frame(p, P_LCP, m, k + 6);
    }
    ppp_progress(p, was);
}

void
np_ppp_byte(np_ppp* p, uint8_t c) {
    if (c == 0x7E) {
        if (p->len >= 4 && p->fcs == 0xF0B8 && !p->esc && p->open) {
            ppp_packet(p);
        }
        p->len = 0;
        p->fcs = 0xFFFF;
        p->esc = 0;
        return;
    }
    if (c == 0x7D) {
        p->esc = 1;
        return;
    }
    if (p->esc) {
        c ^= 0x20;
        p->esc = 0;
    }
    if (p->len < sizeof(p->buf) - DATA) {
        p->buf[DATA + p->len++] = c;
        p->fcs = fcs_add(p->fcs, c);
    } else {
        p->fcs = 0; /* too long: not a frame */
    }
}

void
np_ppp_init(np_ppp* p, int role, np_ring* out, void (*ip)(void*, uint8_t*, int), void* ctx) {
    memset(p, 0, sizeof(*p));
    p->role = (uint8_t)role;
    p->out = out;
    p->ip = ip;
    p->ctx = ctx;
}
void
np_ppp_open(np_ppp* p, uint32_t now) {
    p->accm = 0xFFFFFFFFu;
    p->magic = now * 0x9E3779B1u ^ (p->role ? 0x5A17C0DEu : 0x0DC0FFEEu);
    p->lcp = p->ipcp = p->pap = p->up = p->no_lcp = p->no_ipcp = p->ended = p->tries = p->esc = 0;
    p->len = 0;
    p->fcs = 0xFFFF;
    p->timer = now;
    p->open = 1;
    ppp_request(p);
}
void
np_ppp_close(np_ppp* p) {
    if (p->open) {
        const uint8_t m[4] = {C_TERM, ++p->id, 0, 4};
        ppp_frame(p, P_LCP, m, 4);
    }
    p->open = p->up = p->lcp = p->ipcp = 0;
}
void
np_ppp_tick(np_ppp* p, uint32_t now) {
    if (!p->open || p->up || now - p->timer < RETRY_MS) {
        return;
    }
    p->timer = now;
    if (p->tries >= RETRIES) {
        p->open = 0;
        p->ended = 1;
        return;
    }
    /* the phase's own request only while it is not taken: the peer may be the one who is late */
    if (!(p->lcp & 1) || (p->lcp == 3 && (p->pap == 1 || !(p->ipcp & 1)))) {
        ppp_request(p);
    } else {
        p->tries++;
    }
}

/* ---- Ethernet, ARP ---- */
static void
eth_head(uint8_t* f, const uint8_t* to, const uint8_t* from, uint32_t type) {
    memcpy(f, to, 6);
    memcpy(f + 6, from, 6);
    put16(f + 12, type);
}
static void
arp_fill(uint8_t* f, int op, const uint8_t* mac, uint32_t ip, const uint8_t* to_mac, uint32_t to_ip) {
    memset(f + 14, 0, 46);
    memcpy(f + 14, "\0\001\010\0\006\004", 6);
    put16(f + 20, (uint32_t)op);
    memcpy(f + 22, mac, 6);
    put32(f + 28, ip);
    if (to_mac) {
        memcpy(f + 32, to_mac, 6);
    }
    put32(f + 38, to_ip);
}
static int
arp_ok(const uint8_t* f, int n) {
    return n >= 42 && get16(f + 12) == 0x0806 && !memcmp(f + 14, "\0\001\010\0\006\004", 6);
}
static const uint8_t everyone[6] = {255, 255, 255, 255, 255, 255};

/* ---- a modem game on an Ethernet line ---- */
static void
mg_ask(np_mg* g, int k) {
    uint8_t f[60];
    eth_head(f, everyone, g->lan.mac, 0x0806);
    arp_fill(f, 1, g->lan.mac, g->lan.ip, 0, g->arp[k].ip);
    g->arp[k].asked = g->now;
    g->send(g->ctx, f, sizeof(f));
}
static int
mg_find(np_mg* g, uint32_t ip) {
    for (int i = 0; i < NP_ARP; i++) {
        if (g->arp[i].ip == ip) {
            return i;
        }
    }
    g->arp_next = (uint8_t)(g->arp_next % (NP_ARP - 1) + 1); /* the first one is the router's */
    g->arp[g->arp_next].ip = ip;
    g->arp[g->arp_next].known = 0;
    mg_ask(g, g->arp_next);
    return g->arp_next;
}

static void
mg_ip(void* ctx, uint8_t* ip, int n) {
    np_mg* g = ctx;
    const uint32_t to = get32(ip + 16);
    const uint8_t* mac = everyone;
    if (to != 0xFFFFFFFFu && to != (g->lan.ip | ~g->lan.mask)) {
        const int k = (to ^ g->lan.ip) & g->lan.mask ? 0 : mg_find(g, to);
        if (!g->arp[k].known) { /* lost, as a first packet often is; the game sends it again */
            if (g->now - g->arp[k].asked > 500) {
                mg_ask(g, k);
            }
            return;
        }
        mac = g->arp[k].mac;
    }
    uint8_t* f = ip - 14;
    eth_head(f, mac, g->lan.mac, 0x0800);
    if (n < 46) {
        memset(ip + n, 0, (unsigned)(46 - n));
        n = 46;
    }
    g->send(g->ctx, f, n + 14);
}

void
np_mg_init(np_mg* g, const np_lan* lan, np_frame_fn send, void* ctx) {
    memset(g, 0, sizeof(*g));
    g->lan = *lan;
    g->send = send;
    g->ctx = ctx;
    g->echo = g->verbose = 1;
    np_ppp_init(&g->ppp, NP_SERVER, &g->to_game, mg_ip, g);
    g->arp[0].ip = lan->gateway;
    mg_ask(g, 0);
}

static void
mg_result(np_mg* g, int code) {
    static const char* const words[] = {"\r\nOK\r\n", "\r\nCONNECT 57600\r\n", 0, "\r\nNO CARRIER\r\n"};
    if (g->verbose) {
        ring_text(&g->to_game, words[code]);
    } else {
        const char t[3] = {(char)('0' + code), '\r', 0};
        ring_text(&g->to_game, t);
    }
}

static void
mg_dial(np_mg* g) {
    mg_result(g, 1);
    g->data = 1;
    g->plus = 0;
    g->ppp.local = g->lan.gateway;
    g->ppp.remote = g->lan.ip;
    g->ppp.dns[0] = g->lan.dns[0];
    g->ppp.dns[1] = g->lan.dns[1];
    np_ppp_open(&g->ppp, g->now);
}
static void
mg_end(np_mg* g, int code) {
    g->ppp.open = g->ppp.up = 0;
    g->data = 0;
    g->n = 0;
    g->plus = 0;
    if (code >= 0) {
        mg_result(g, code);
    }
}

static char
upper(char c) {
    return c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
}

static void
mg_command(np_mg* g) {
    const int n = g->n < (int)sizeof(g->line) ? g->n : (int)sizeof(g->line);
    if (n < 2 || upper(g->line[0]) != 'A' || upper(g->line[1]) != 'T') {
        return;
    }
    for (int i = 2; i < n;) {
        const char c = upper(g->line[i++]);
        if (c == 'D' || c == 'A') {
            mg_dial(g);
            return;
        }
        if (c == '+' || c == '%' || c == '\\' || c == '*') {
            break; /* the rest belongs to it */
        }
        if (c == '&' && i < n) {
            i++;
        }
        int v = 0;
        while (i < n && ((g->line[i] >= '0' && g->line[i] <= '9') || g->line[i] == '=' || g->line[i] == '?')) {
            v = g->line[i++] - '0';
        }
        if (c == 'E') {
            g->echo = v != 0;
        } else if (c == 'V') {
            g->verbose = v != 0;
        } else if (c == 'Z') {
            g->echo = g->verbose = 1;
        }
    }
    mg_result(g, 0);
}

void
np_mg_from_game(np_mg* g, const uint8_t* d, int n) {
    for (int i = 0; i < n; i++) {
        const uint8_t c = d[i];
        if (g->data) {
            np_ppp_byte(&g->ppp, c);
            g->plus = c == '+' && g->plus < 3 ? g->plus + 1 : 0;
            g->plus_at = g->now;
            if (g->ppp.ended) {
                mg_end(g, 3);
            }
            continue;
        }
        if (c == '\r') {
            if (g->echo && g->n) {
                ring_text(&g->to_game, "\r");
            }
            mg_command(g);
            g->n = 0;
        } else if (c == 8 || c == 0x7F) {
            g->n = (uint8_t)(g->n ? g->n - 1 : 0);
        } else if (c >= 0x20 && c < 0x7E) {
            if (g->n < sizeof(g->line)) {
                g->line[g->n++] = (char)c;
            }
            if (g->echo && ring_room(&g->to_game)) {
                ring_put(&g->to_game, c);
            }
        }
    }
}

int
np_mg_to_game(np_mg* g, uint8_t* d, int max) {
    return np_ring_get(&g->to_game, d, max);
}

void
np_mg_hangup(np_mg* g) {
    if (g->data) {
        mg_end(g, -1);
        g->to_game.r = g->to_game.w; /* nothing of this call is left for the next one */
    }
}
int
np_mg_carrier(const np_mg* g) {
    return g->data;
}

void
np_mg_frame(np_mg* g, const uint8_t* f, int n) {
    if (arp_ok(f, n)) {
        const uint32_t from = get32(f + 28);
        for (int i = 0; i < NP_ARP; i++) {
            if (from && g->arp[i].ip == from) {
                memcpy(g->arp[i].mac, f + 22, 6);
                g->arp[i].known = 1;
            }
        }
        if (get16(f + 20) == 1 && get32(f + 38) == g->lan.ip) {
            uint8_t r[60];
            eth_head(r, f + 22, g->lan.mac, 0x0806);
            arp_fill(r, 2, g->lan.mac, g->lan.ip, f + 22, from);
            g->send(g->ctx, r, sizeof(r));
        }
        return;
    }
    if (n < 34 || get16(f + 12) != 0x0800 || (f[14] >> 4) != 4 || get32(f + 30) != g->lan.ip) {
        return;
    }
    const int len = (int)get16(f + 16);
    if (len >= 20 && len <= n - 14) {
        np_ppp_send(&g->ppp, f + 14, len);
    }
}

void
np_mg_tick(np_mg* g, uint32_t now) {
    g->now = now;
    if (!g->arp[0].known && now - g->arp[0].asked > 1000) {
        mg_ask(g, 0);
    }
    if (g->data && g->plus == 3 && now - g->plus_at > 1000) {
        mg_end(g, 0); /* +++ and then nothing: back to commands. What follows is ATH */
    }
    np_ppp_tick(&g->ppp, now);
    if (g->data && g->ppp.ended) {
        mg_end(g, 3);
    }
}

/* ---- an Ethernet game on a dial-up line ---- */
enum { EG_DIAL, EG_WAIT, EG_LINE_END, EG_PPP };
static const uint8_t router_mac[6] = {0x02, 0x4E, 0x50, 0x00, 0x00, 0x01};

static void
eg_ip(void* ctx, uint8_t* ip, int n) {
    np_eg* g = ctx;
    if (!g->have_mac) {
        return;
    }
    eth_head(ip - 14, g->mac, router_mac, 0x0800);
    if (n < 46) {
        memset(ip + n, 0, (unsigned)(46 - n));
        n = 46;
    }
    g->give(g->ctx, ip - 14, n + 14);
}

void
np_eg_init(np_eg* g, np_frame_fn give, void* ctx) {
    memset(g, 0, sizeof(*g));
    g->give = give;
    g->ctx = ctx;
    np_ppp_init(&g->ppp, NP_CLIENT, &g->to_line, eg_ip, g);
}

static uint32_t
sum16(const uint8_t* d, int n, uint32_t s) {
    for (int i = 0; i + 1 < n; i += 2) {
        s += get16(d + i);
    }
    if (n & 1) {
        s += (uint32_t)d[n - 1] << 8;
    }
    while (s >> 16) {
        s = (s & 0xFFFF) + (s >> 16);
    }
    return s;
}

/* The game asks for an address: it gets the one of the call. While there is no call it gets no answer, and asks again. */
static void
eg_dhcp(np_eg* g, const uint8_t* b, int n) {
    int type = 0;
    uint32_t wanted = 0;
    if (n < 240 || b[0] != 1 || get32(b + 236) != 0x63825363u || !g->ppp.up) {
        return;
    }
    for (int i = 240; i < n && b[i] != 255;) {
        if (!b[i]) {
            i++;
            continue;
        }
        if (i + 2 > n || i + 2 + b[i + 1] > n) {
            return;
        }
        if (b[i] == 53 && b[i + 1] == 1) {
            type = b[i + 2];
        } else if (b[i] == 50 && b[i + 1] == 4) {
            wanted = get32(b + i + 2);
        }
        i += 2 + b[i + 1];
    }
    if (type != 1 && type != 3 && type != 8) {
        return;
    }
    if (type == 3 && !wanted) {
        wanted = get32(b + 12);
    }
    const uint32_t ip = g->ppp.local, router = (ip & 0xFFFFFF00u) | ((ip & 0xFF) == 1 ? 2 : 1);
    const int refuse = type == 3 && wanted && wanted != ip; /* an address of an earlier call */
    uint8_t* f = g->reply;
    uint8_t* r = f + 42;
    memset(f, 0, sizeof(g->reply));
    r[0] = 2;
    r[1] = 1;
    r[2] = 6;
    memcpy(r + 4, b + 4, 4);
    memcpy(r + 10, b + 10, 2);
    put32(r + 16, refuse ? 0 : ip);
    put32(r + 20, router);
    memcpy(r + 28, b + 28, 16);
    put32(r + 236, 0x63825363u);
    uint8_t* o = r + 240;
    memcpy(o, "\065\001", 2);
    o[2] = refuse ? 6 : type == 1 ? 2 : 5;
    o += 3;
    o[0] = 54, o[1] = 4, put32(o + 2, router), o += 6;
    if (!refuse) {
        o[0] = 51, o[1] = 4, put32(o + 2, 86400), o += 6;
        o[0] = 1, o[1] = 4, put32(o + 2, 0xFFFFFF00u), o += 6;
        o[0] = 3, o[1] = 4, put32(o + 2, router), o += 6;
        const int two = g->ppp.dns[1] && g->ppp.dns[1] != g->ppp.dns[0];
        if (g->ppp.dns[0]) {
            o[0] = 6, o[1] = (uint8_t)(two ? 8 : 4), put32(o + 2, g->ppp.dns[0]);
            if (two) {
                put32(o + 6, g->ppp.dns[1]);
            }
            o += 2 + o[1];
        }
    }
    *o = 255;
    uint8_t* ih = f + 14;
    eth_head(f, g->mac, router_mac, 0x0800);
    memcpy(f, everyone, 6);
    ih[0] = 0x45;
    put16(ih + 2, 20 + 8 + 300);
    ih[8] = 64;
    ih[9] = 17;
    put32(ih + 12, router);
    put32(ih + 16, 0xFFFFFFFFu);
    put16(ih + 10, ~sum16(ih, 20, 0) & 0xFFFF);
    put16(ih + 20, 67);
    put16(ih + 22, 68);
    put16(ih + 24, 8 + 300);
    uint32_t s = sum16(ih + 20, 8 + 300, 0);
    s = ~sum16(ih + 12, 8, s + 17 + 8 + 300) & 0xFFFF;
    put16(ih + 26, s ? s : 0xFFFF);
    g->give(g->ctx, f, sizeof(g->reply));
}

void
np_eg_from_game(np_eg* g, const uint8_t* f, int n) {
    if (n < 34) {
        return;
    }
    memcpy(g->mac, f + 6, 6);
    g->have_mac = 1;
    if (arp_ok(f, n)) { /* everybody but the game itself is behind the router */
        const uint32_t who = get32(f + 38);
        if (get16(f + 20) == 1 && who != g->ppp.local && who != get32(f + 28) && get32(f + 28)) {
            uint8_t r[60];
            eth_head(r, f + 6, router_mac, 0x0806);
            arp_fill(r, 2, router_mac, who, f + 22, get32(f + 28));
            g->give(g->ctx, r, sizeof(r));
        }
        return;
    }
    const uint8_t* ip = f + 14;
    const int len = (int)get16(ip + 2), head = (ip[0] & 15) * 4;
    if (get16(f + 12) != 0x0800 || (ip[0] >> 4) != 4 || head < 20 || len < head || len > n - 14) {
        return;
    }
    if (ip[9] == 17 && len >= head + 8 && get16(ip + head + 2) == 67) {
        eg_dhcp(g, ip + head + 8, len - head - 8);
        return;
    }
    if (f[0] & 1) { /* a shout to the home network: there is nobody on the line */
        return;
    }
    np_ppp_send(&g->ppp, ip, len);
}

void
np_eg_line(np_eg* g, const uint8_t* d, int n) {
    static const char connect[] = "CONNECT";
    for (int i = 0; i < n; i++) {
        const uint8_t c = d[i];
        if (g->state == EG_PPP) {
            np_ppp_byte(&g->ppp, c);
        } else if (g->state == EG_WAIT) {
            g->match = (uint8_t)(c == connect[g->match] ? g->match + 1 : c == 'C');
            if (g->match == 7) {
                g->state = EG_LINE_END;
            }
        } else if (g->state == EG_LINE_END && (c == '\n' || c == 0x7E)) {
            g->state = EG_PPP;
            np_ppp_open(&g->ppp, g->now);
        }
    }
}

int
np_eg_to_line(np_eg* g, uint8_t* d, int max) {
    return np_ring_get(&g->to_line, d, max);
}

void
np_eg_tick(np_eg* g, uint32_t now) {
    g->now = now;
    if (g->state == EG_DIAL && now - g->at > 1500) { /* a pause first: the modem at the other end may still be in the last call */
        ring_text(&g->to_line, "ATDT555\r");
        g->state = EG_WAIT;
        g->match = 0;
        g->at = now;
    } else if ((g->state == EG_WAIT || g->state == EG_LINE_END) && now - g->at > 60000) {
        g->state = EG_DIAL;
        g->at = now;
    } else if (g->state == EG_PPP) {
        np_ppp_tick(&g->ppp, now);
        if (g->ppp.ended) {
            g->ppp.ended = g->ppp.up = 0;
            ring_text(&g->to_line, "+++");
            g->state = EG_DIAL;
            g->at = now;
        }
    }
}
