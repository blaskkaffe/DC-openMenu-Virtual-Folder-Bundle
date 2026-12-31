/* The bridge between two real network stacks (lwIP): one is the game, the other the network. Two processes, joined by a datagram socket.
 *   sh run.sh <lwIP 2.2 folder>
 * modem game on Ethernet: lwIP dials with AT commands and is a PPP client; the other lwIP is a PC on the LAN with a TCP and a UDP echo.
 * Ethernet game on a line: lwIP asks DHCP on an Ethernet interface; the other one answers the call as a PPP server.
 * Both ways a file goes there and back over TCP, with and without lost packets, then the line is dropped and dialled again. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/etharp.h"
#include "netif/ethernet.h"
#include "lwip/init.h"
#include "lwip/tcp.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"
#include "netif/ppp/pppapi.h"
#include "netif/ppp/pppos.h"

#include "../np_bridge.h"

#define IP(a, b, c, d) ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))
#define BYTES 200000
static int wire, loss;
static struct netif nif;
static np_mg mg;
static np_eg eg;

u32_t
sys_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (u32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
u32_t
sys_jiffies(void) {
    return sys_now();
}
static void
fail(const char* s) {
    printf("FAILED: %s\n", s);
    fflush(stdout);
    _exit(1);
}
static void
put_wire(const void* d, int n) {
    if (!(loss && rand() % loss == 0)) {
        while (send(wire, d, (size_t)n, 0) < 0) usleep(100);
    }
}

/* an Ethernet interface of lwIP: out by eth_out */
static void (*eth_out)(uint8_t* f, int n);
static err_t
eth_link(struct netif* n, struct pbuf* p) {
    static uint8_t f[1600];
    (void)n;
    int len = pbuf_copy_partial(p, f, sizeof(f), 0);
    if (len < 60) memset(f + len, 0, (size_t)(60 - len)), len = 60;
    eth_out(f, len);
    return ERR_OK;
}
static err_t
eth_init(struct netif* n) {
    n->name[0] = 'e';
    n->output = etharp_output;
    n->linkoutput = eth_link;
    n->mtu = 1500;
    n->hwaddr_len = 6;
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_LINK_UP;
    return ERR_OK;
}
static int
eth_in(void* ctx, uint8_t* f, int n) {
    (void)ctx;
    struct pbuf* p = pbuf_alloc(PBUF_RAW, (u16_t)n, PBUF_POOL);
    if (!p) return 0;
    pbuf_take(p, f, (u16_t)n);
    if (nif.input(p, &nif) != ERR_OK) pbuf_free(p);
    return 1;
}

/* echo servers */
static err_t
echo_recv(void* a, struct tcp_pcb* t, struct pbuf* p, err_t e) {
    (void)a, (void)e;
    if (!p) {
        tcp_close(t);
        return ERR_OK;
    }
    if (p->tot_len > tcp_sndbuf(t)) return ERR_MEM;
    for (struct pbuf* q = p; q; q = q->next)
        if (tcp_write(t, q->payload, q->len, TCP_WRITE_FLAG_COPY | (q->next ? TCP_WRITE_FLAG_MORE : 0)) != ERR_OK) fail("echo");
    tcp_recved(t, p->tot_len);
    pbuf_free(p);
    tcp_output(t);
    return ERR_OK;
}
static err_t
echo_accept(void* a, struct tcp_pcb* t, err_t e) {
    (void)a, (void)e;
    tcp_recv(t, echo_recv);
    return ERR_OK;
}
static void
echo_udp(void* a, struct udp_pcb* u, struct pbuf* p, const ip_addr_t* from, u16_t port) {
    (void)a;
    udp_sendto(u, p, from, port);
    pbuf_free(p);
}
static void
echo_start(void) {
    struct tcp_pcb* t = tcp_new();
    tcp_bind(t, IP_ADDR_ANY, 7);
    t = tcp_listen(t);
    tcp_accept(t, echo_accept);
    struct udp_pcb* u = udp_new();
    udp_bind(u, IP_ADDR_ANY, 7);
    udp_recv(u, echo_udp, 0);
}

/* the game's side of it */
static int sent, back, udp_ok;
static uint8_t
pattern(int i) {
    return (uint8_t)(i * 7 + (i >> 8) * 13);
}
static void
push(struct tcp_pcb* t) {
    uint8_t b[1000];
    while (sent < BYTES) {
        int n = BYTES - sent;
        if (n > (int)sizeof(b)) n = sizeof(b);
        for (int i = 0; i < n; i++) b[i] = pattern(sent + i);
        if (tcp_sndbuf(t) < n || tcp_write(t, b, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) break;
        sent += n;
    }
    tcp_output(t);
}
static err_t
got(void* a, struct tcp_pcb* t, struct pbuf* p, err_t e) {
    (void)a, (void)e;
    if (!p) return ERR_OK;
    for (struct pbuf* q = p; q; q = q->next)
        for (int i = 0; i < q->len; i++)
            if (((uint8_t*)q->payload)[i] != pattern(back++)) fail("a wrong byte");
    tcp_recved(t, p->tot_len);
    pbuf_free(p);
    push(t);
    return ERR_OK;
}
static err_t
acked(void* a, struct tcp_pcb* t, u16_t n) {
    (void)a, (void)n;
    push(t);
    return ERR_OK;
}
static err_t
connected(void* a, struct tcp_pcb* t, err_t e) {
    (void)a, (void)e;
    push(t);
    return ERR_OK;
}
static void
got_udp(void* a, struct udp_pcb* u, struct pbuf* p, const ip_addr_t* from, u16_t port) {
    (void)a, (void)u, (void)from, (void)port;
    udp_ok = p->tot_len == 1400;
    pbuf_free(p);
}
static void (*step)(void);
static void
transfer(uint32_t host) {
    ip_addr_t to;
    ip_addr_set_ip4_u32_val(to, lwip_htonl(host));
    struct udp_pcb* u = udp_new();
    udp_recv(u, got_udp, 0);
    udp_ok = sent = back = 0;
    u32_t t0 = sys_now(), last = t0 - 1000;
    while (!udp_ok) {
        if (sys_now() - last > 300) {
            struct pbuf* p = pbuf_alloc(PBUF_TRANSPORT, 1400, PBUF_RAM);
            memset(p->payload, 0x7E, 1400); /* the worst case: every byte doubled */
            udp_sendto(u, p, &to, 7);
            pbuf_free(p);
            last = sys_now();
        }
        step();
        if (sys_now() - t0 > 20000) fail("no UDP answer");
    }
    udp_remove(u);
    struct tcp_pcb* t = tcp_new();
    tcp_recv(t, got);
    tcp_sent(t, acked);
    tcp_connect(t, &to, 7, connected);
    while (back < BYTES) {
        step();
        if (sys_now() - t0 > 90000) fail("TCP does not finish");
    }
    printf("  %d bytes there and back in %u ms\n", back, sys_now() - t0);
    tcp_abort(t);
}

/* ---- a modem game on Ethernet ---- */
static ppp_pcb* ppp;
static struct netif pif;
static int ppp_state = -1;
static void
ppp_status(ppp_pcb* p, int e, void* c) {
    (void)p, (void)c;
    ppp_state = e;
}
static u32_t
to_bridge(ppp_pcb* p, const void* d, u32_t n, void* c) {
    (void)p, (void)c;
    np_mg_from_game(&mg, d, (int)n);
    return n;
}
static int
frame_out(void* c, uint8_t* f, int n) {
    (void)c;
    put_wire(f, n);
    return 1;
}
static int text_mode;
static char text[300];
static void
mg_step(void) {
    uint8_t f[1600];
    ssize_t n;
    while (np_ppp_room(&mg.ppp) && (n = recv(wire, f, sizeof(f), MSG_DONTWAIT)) > 0) np_mg_frame(&mg, f, (int)n);
    np_mg_tick(&mg, sys_now());
    int k = np_mg_to_game(&mg, f, 700);
    if (k && text_mode) {
        strncat(text, (char*)f, (size_t)k);
    } else if (k) {
        pppos_input(ppp, f, k);
    }
    sys_check_timeouts();
    usleep(200);
}
static void
say(const char* s, const char* answer) {
    text[0] = 0;
    text_mode = 1;
    np_mg_from_game(&mg, (const uint8_t*)s, (int)strlen(s));
    for (int i = 0; i < 20000 && !strstr(text, answer); i++) {
        mg_step();
    }
    if (!strstr(text, answer)) fail(s);
    text_mode = 0;
}
static void
modem_game(void) {
    const np_lan lan = {IP(192, 168, 1, 50), 0xFFFFFF00u, IP(192, 168, 1, 1), {IP(9, 9, 9, 9), IP(8, 8, 4, 4)}, {2, 1, 2, 3, 4, 5}};
    step = mg_step;
    np_mg_init(&mg, &lan, frame_out, 0);
    ppp = pppos_create(&pif, to_bridge, ppp_status, 0);
    ppp_set_usepeerdns(ppp, 1);
    ppp_set_default(ppp);
    for (int call = 0; call < 3; call++) {
        say("AT&F\r", "OK\r\n");
        say("ATE0V1X4S0=0\r", "OK\r\n");
        say("ATDT5551234\r", "CONNECT 57600\r\n");
        ppp_state = -1;
        const u32_t t0 = sys_now();
        ppp_connect(ppp, 0);
        while (ppp_state < 0 && sys_now() - t0 < 15000) step();
        if (ppp_state != PPPERR_NONE) fail("the call does not come up");
        if (ip4_addr_get_u32(netif_ip4_addr(&pif)) != lwip_htonl(lan.ip) || ip_addr_get_ip4_u32(dns_getserver(0)) != lwip_htonl(lan.dns[0])) fail("addresses");
        printf("  call %d is up after %u ms\n", call + 1, sys_now() - t0);
        transfer(call == 1 ? IP(10, 1, 2, 3) : IP(192, 168, 1, 1)); /* beyond the router, too */
        const u32_t t1 = sys_now();
        while (sys_now() - t1 < 1500) step(); /* the game's echo requests get their answers */
        if (ppp_state != PPPERR_NONE) fail("the call was lost");
        ppp_state = -1;
        if (call == 1) {
            np_mg_hangup(&mg);
            ppp_close(ppp, 1);
        } else {
            ppp_close(ppp, 0);
        }
        for (int i = 0; i < 20000 && ppp_state < 0; i++) mg_step();
        if (ppp_state < 0 || np_mg_carrier(&mg)) fail("hanging up");
    }
}

/* ---- an Ethernet game on a line ---- */
static uint8_t held[32][1600]; /* the adapter's memory, as the game sees it */
static int held_n[32], held_r, held_w;
static void
eg_out(uint8_t* f, int n) {
    if (held_w - held_r < 32) {
        memcpy(held[held_w % 32], f, (size_t)n);
        held_n[held_w++ % 32] = n;
    }
}
static void
eg_step(void) {
    uint8_t f[1600];
    ssize_t n;
    while ((n = recv(wire, f, sizeof(f), MSG_DONTWAIT)) > 0) np_eg_line(&eg, f, (int)n);
    while (held_r != held_w && np_ppp_room(&eg.ppp)) np_eg_from_game(&eg, held[held_r % 32], held_n[held_r % 32]), held_r++;
    np_eg_tick(&eg, sys_now());
    int k = np_eg_to_line(&eg, f, 700);
    if (k) put_wire(f, k);
    sys_check_timeouts();
    usleep(200);
}
static void
ethernet_game(void) {
    ip4_addr_t zero = {0};
    step = eg_step;
    eth_out = eg_out;
    np_eg_init(&eg, eth_in, 0);
    memcpy(nif.hwaddr, "\0\xd0\xf1\1\2\3", 6);
    netif_add(&nif, &zero, &zero, &zero, 0, eth_init, ethernet_input);
    netif_set_default(&nif);
    netif_set_up(&nif);
    dhcp_start(&nif);
    const u32_t t0 = sys_now();
    while (!dhcp_supplied_address(&nif)) {
        step();
        if (sys_now() - t0 > 30000) fail("no address");
    }
    if (ip4_addr_get_u32(netif_ip4_addr(&nif)) != lwip_htonl(IP(10, 5, 0, 2))) fail("the wrong address");
    if (ip_addr_get_ip4_u32(dns_getserver(0)) != lwip_htonl(IP(10, 5, 0, 1))) fail("the wrong name server");
    printf("  address after %u ms\n", sys_now() - t0);
    transfer(IP(10, 5, 0, 1));
    put_wire("HANGUP", 6);
    const u32_t t1 = sys_now();
    while (eg.ppp.up && sys_now() - t1 < 10000) step();
    if (eg.ppp.up) fail("the end of the call is not seen");
    while (!eg.ppp.up && sys_now() - t1 < 20000) step();
    if (!eg.ppp.up) fail("no second call");
    printf("  called again after %u ms\n", sys_now() - t1);
    transfer(IP(10, 5, 0, 1));
}

/* ---- the network ---- */
static u32_t
to_wire(ppp_pcb* p, const void* d, u32_t n, void* c) {
    (void)p, (void)c;
    put_wire(d, (int)n);
    return n;
}
static void
wire_out(uint8_t* f, int n) {
    put_wire(f, n);
}
static void
network(int ethernet) {
    uint8_t f[1600];
    ssize_t n;
    echo_start();
    if (ethernet) {
        ip4_addr_t a, m, g, a2;
        IP4_ADDR(&a, 192, 168, 1, 1);
        IP4_ADDR(&a2, 10, 1, 2, 3); /* somebody beyond the router: the same machine under another name */
        IP4_ADDR(&m, 255, 255, 255, 0);
        IP4_ADDR(&g, 192, 168, 1, 50);
        eth_out = wire_out;
        static struct netif far;
        memcpy(nif.hwaddr, "\2\2\2\2\2\2", 6);
        netif_add(&nif, &a, &m, &g, 0, eth_init, ethernet_input);
        netif_add(&far, &a2, &m, &g, 0, eth_init, ethernet_input);
        netif_set_default(&nif);
        netif_set_up(&nif);
        netif_set_up(&far);
    }
    int up = 0;
    for (;;) {
        while ((n = recv(wire, f, sizeof(f), MSG_DONTWAIT)) > 0) {
            if (ethernet) {
                eth_in(0, f, (int)n);
            } else if (up == 1 && n == 6 && !memcmp(f, "HANGUP", 6)) {
                ppp_close(ppp, 0);
                up = 2;
            } else if (up != 1 && n >= 4 && memmem(f, (size_t)n, "ATDT", 4)) {
                if (up) {
                    ppp_free(ppp);
                }
                const int l = loss;
                loss = 0;
                put_wire("\r\nCONNECT 115200\r\n", 18);
                loss = l;
                ip4_addr_t us, them;
                IP4_ADDR(&us, 10, 5, 0, 1);
                IP4_ADDR(&them, 10, 5, 0, 2);
                ppp = pppos_create(&pif, to_wire, ppp_status, 0);
                ppp_set_ipcp_ouraddr(ppp, &us);
                ppp_set_ipcp_hisaddr(ppp, &them);
                ip4_addr_t d = us;
                ppp_set_ipcp_dnsaddr(ppp, 0, &d);
                ppp_set_ipcp_dnsaddr(ppp, 1, &d);
                ppp_set_auth(ppp, PPPAUTHTYPE_PAP, "dream", "dreamcast");
                ppp_set_auth_required(ppp, 1);
                ppp_set_default(ppp);
                ppp_listen(ppp);
                up = 1;
            } else if (up) {
                pppos_input(ppp, f, (int)n);
            }
        }
        sys_check_timeouts();
        usleep(100);
    }
}

/* Bytes that make no sense, in any state: nothing may be written outside, nothing may loop. */
static int
drop(void* c, uint8_t* f, int n) {
    (void)c, (void)f;
    if (n < 0 || n > 1514) fail("a frame of an impossible size");
    return 1;
}
static uint16_t
fcs16(const uint8_t* d, int n) {
    uint16_t f = 0xFFFF;
    while (n--) {
        f ^= *d++;
        for (int i = 0; i < 8; i++) f = (uint16_t)(f & 1 ? f >> 1 ^ 0x8408 : f >> 1);
    }
    return (uint16_t)~f;
}
static void
noise(void) {
    static uint8_t b[2000], w[4100], out[4096];
    const np_lan lan = {IP(192, 168, 1, 50), 0xFFFFFF00u, IP(192, 168, 1, 1), {1, 2}, {2, 1, 2, 3, 4, 5}};
    np_mg_init(&mg, &lan, drop, 0);
    np_eg_init(&eg, drop, 0);
    for (int i = 0; i < 400000; i++) {
        int n = rand() % (i % 50 ? 80 : 1600);
        for (int k = 0; k < n; k++) b[k] = (uint8_t)rand();
        if (n > 40) {
            static const uint8_t proto[][4] = {{255, 3, 0xC0, 0x21}, {255, 3, 0x80, 0x21}, {255, 3, 0, 0x21}, {255, 3, 0xC0, 0x23}, {255, 3, 0x80, 0xFD}};
            memcpy(b, proto[rand() % 5], 4);
            b[4] = (uint8_t)(rand() % 12);
            b[6] = 0;
            b[7] = (uint8_t)(rand() % 80);
            for (int k = 8; k < 30; k += 6) b[k] = (uint8_t)(rand() % 9), b[k + 1] = (uint8_t)(rand() % 8);
        }
        const uint16_t c = fcs16(b, n);
        int k = 0;
        w[k++] = 0x7E;
        for (int j = 0; j < n + 2; j++) {
            uint8_t v = j < n ? b[j] : (uint8_t)(j == n ? c : c >> 8);
            if (v == 0x7E || v == 0x7D || v < 32) w[k++] = 0x7D, v ^= 0x20;
            w[k++] = v;
        }
        w[k++] = 0x7E;
        if (i % 200 == 0) np_mg_hangup(&mg), np_mg_from_game(&mg, (const uint8_t*)"ATD1\r", 5), eg.state = 1, np_eg_line(&eg, (const uint8_t*)"CONNECT\n", 8);
        np_mg_from_game(&mg, w, k);
        np_eg_line(&eg, w, k);
        if (n > 20) {
            b[12] = 8, b[13] = (uint8_t)(rand() % 2 ? 0 : 6);
            b[14] = 0x45;
            if (rand() % 2) memcpy(b + 30, "\300\250\1\62", 4), b[16] = (uint8_t)(n >> 8), b[17] = (uint8_t)(n - 14);
        }
        np_mg_frame(&mg, b, n);
        np_eg_from_game(&eg, b, n);
        np_mg_tick(&mg, (uint32_t)i * 7);
        np_eg_tick(&eg, (uint32_t)i * 7);
        np_mg_to_game(&mg, out, rand() % 4096);
        np_eg_to_line(&eg, out, rand() % 4096);
    }
    printf("  survived\n");
}

static void
run(const char* name, int ethernet, int l) {
    int s[2];
    printf("%s, %s\n", name, l ? "1 packet in 40 lost" : "clean line");
    fflush(stdout);
    socketpair(AF_UNIX, SOCK_DGRAM, 0, s);
    const pid_t p = fork();
    lwip_init();
    loss = l;
    if (!p) {
        wire = s[1];
        network(ethernet);
    }
    wire = s[0];
    const pid_t q = fork(); /* lwIP cannot be reset: a new process for each game */
    if (!q) {
        ethernet ? modem_game() : ethernet_game();
        fflush(stdout);
        _exit(0);
    }
    int st = 0;
    waitpid(q, &st, 0);
    kill(p, 9);
    waitpid(p, 0, 0);
    close(s[0]);
    close(s[1]);
    if (st) _exit(1);
}

int
main(void) {
    setvbuf(stdout, 0, _IOLBF, 0);
    printf("noise\n");
    noise();
    for (int l = 0; l < 2; l++) {
        const pid_t p = fork();
        if (!p) {
            run("modem game on Ethernet", 1, l * 40);
            _exit(0);
        }
        int st;
        waitpid(p, &st, 0);
        if (st) return 1;
        if (!fork()) {
            run("Ethernet game on a line", 0, l * 40);
            _exit(0);
        }
        wait(&st);
        if (st) return 1;
    }
    puts("ok");
    return 0;
}
