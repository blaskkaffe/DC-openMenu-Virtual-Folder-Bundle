/*
 * File: dcnow_net.c
 * Project: openmenu
 * Dreamcast Now! networking: expansion device detection and ISP settings.
 */

#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <arch/timer.h>
#include <dc/asic.h>
#include <dc/flashrom.h>
#include <dc/modem/modem.h>
#include <dc/net/broadband_adapter.h>
#include <dc/net/lan_adapter.h>
#include <kos/mutex.h>
#include <kos/net.h>
#include <kos/thread.h>
#include <netinet/in.h>
#include <openmenu_settings.h>
#include <sd_savefile.h>
#include <ppp/ppp.h>
#include <sys/socket.h>

#include "backend/dcnow_fetch.h"
#include "backend/dcnow_net.h"
#include "backend/dcnow_vmu.h"
#include "backend/netsel.h"
#include "backend/w5500_net.h"
#include "backend/online_time_sync.h"
#include "backend/serial_port.h"
#include "backend/serial_speed.h"

static int device_probed = 0;
/* Set once modem_init() has run, which leaves an interrupt hook for the teardown. */
static int modem_was_used = 0;
/* KOS declares this in kernel/net/net_dhcp.h, which it does not install, yet
 * it is the only way to ask for a lease again once net_init() has run. */
extern int net_dhcp_request(uint32_t required_address);

static mutex_t probe_mutex = MUTEX_INITIALIZER;
static dcnow_device_t device_found = DCNOW_DEV_NONE;

dcnow_device_t
dcnow_detect_device(void) {
    mutex_lock(&probe_mutex);
    if (!device_probed) {
        device_probed = 1;

        /* The adapter probes also register the interface with KOS for the
         * later net_init(), so this must only ever run once. */
        if (bba_init() == 0) {
            device_found = DCNOW_DEV_BBA;
        } else if (la_init() == 0) {
            device_found = DCNOW_DEV_LAN;
        } else if (modem_init()) {
            /* Leave the modem powered down until a dial is requested. */
            modem_was_used = 1;
            modem_shutdown();
            device_found = DCNOW_DEV_MODEM;
        }
    }
    mutex_unlock(&probe_mutex);
    return device_found;
}

/* The same probe on a worker below the menu, so the screen that waits for it keeps moving (a modem's probe takes a while, and the
 * menu stood still for it). 1 and the device once it is done, 0 while it runs. */
static volatile int probe_state; /* 0 not started, 1 running, 2 done */

static void*
probe_main(void* param) {
    (void)param;
    thd_set_prio(thd_get_current(), PRIO_DEFAULT + 4);
    dcnow_detect_device();
    probe_state = 2;
    return NULL;
}

int
dcnow_detect_device_async(dcnow_device_t* out) {
    if (probe_state == 0) {
        probe_state = 1;
        if (!thd_create(1, probe_main, NULL)) {
            dcnow_detect_device(); /* no thread: as before */
            probe_state = 2;
        }
    }
    if (probe_state != 2) {
        return 0;
    }
    *out = device_found;
    return 1;
}

static dcnow_device_t active_device;

dcnow_device_t
dcnow_device_hint(void) {
    return active_device != DCNOW_DEV_NONE ? active_device : device_found;
}

const char*
dcnow_device_short_name(dcnow_device_t dev) {
    switch (dev) {
        case DCNOW_DEV_MODEM: return "modem";
        case DCNOW_DEV_BBA: return "broadband adapter";
        case DCNOW_DEV_LAN: return "LAN adapter";
        case DCNOW_DEV_SERIAL: return "DreamPi cable";
        case DCNOW_DEV_W5500: return "W5500";
        default: return "nothing";
    }
}

const char*
dcnow_device_name(dcnow_device_t dev) {
    switch (dev) {
        case DCNOW_DEV_MODEM: return "Dial-Up Modem";
        case DCNOW_DEV_BBA: return "Broadband Adapter (HIT-0400)";
        case DCNOW_DEV_LAN: return "LAN Adapter (HIT-0300)";
        case DCNOW_DEV_SERIAL: return "Serial Cable (DreamPi)";
        case DCNOW_DEV_W5500: return "W5500 Ethernet";
        default: return "None detected";
    }
}

static void
address_from_flashrom(dcnow_isp_t* out, const flashrom_ispcfg_t* cfg) {
    out->ethernet_static = (cfg->method == FLASHROM_ISP_STATIC);
    out->pppoe = (cfg->method == FLASHROM_ISP_PPPOE);
    if (cfg->valid_fields & FLASHROM_ISP_IP) {
        memcpy(out->ip, cfg->ip, 4);
    }
    if (cfg->valid_fields & FLASHROM_ISP_NETMASK) {
        memcpy(out->netmask, cfg->nm, 4);
    }
    if (cfg->valid_fields & FLASHROM_ISP_GATEWAY) {
        memcpy(out->gateway, cfg->gw, 4);
    }
    if (cfg->valid_fields & FLASHROM_ISP_DNS) {
        memcpy(out->dns, cfg->dns[0], 4);
    }
}

void
dcnow_read_isp(dcnow_isp_t* out) {
    flashrom_ispcfg_t sega;
    flashrom_ispcfg_t pw;

    memset(out, 0, sizeof(*out));
    /* Block 0xE0 on the Sega side is the only place a static address is stored. */
    if (flashrom_get_ispcfg(&sega) == 0) {
        address_from_flashrom(out, &sega);
    } else if (flashrom_get_pw_ispcfg(&pw) == 0) {
        address_from_flashrom(out, &pw);
    }
}

/* Dial speed. MODEM_SPEED_V8_AUTO lets the modems pick the best rate. Set to
 * MODEM_SPEED_V8_14400 to cap the handshake for a marginal DreamPi line. */
#define DCNOW_MODEM_SPEED     MODEM_SPEED_V8_AUTO

#define DCNOW_DIAL_TIMEOUT_MS 90000
#define DCNOW_COOLDOWN_MS     5000

/* What the modem and the serial link dial and log in with: DreamPi's fixed values unless the ISP settings say otherwise. */
static char dial_number[24] = DCNOW_DIAL_NUMBER;
static char dial_login[24] = DCNOW_DIAL_LOGIN;
static char dial_password[24] = DCNOW_DIAL_PASSWORD;
/* The network settings of an adapter: 0 the console's own (flash ROM), 1 DHCP, 2 the address below. */
static int isp_mode = 0;
static dcnow_isp_t isp_fixed;
/* The Settings value "Connection" (netsel.h) and which ways have answered a probe since the start (bits of netsel_bit). */
static volatile int iface_setting = NETSEL_AUTO;
static volatile unsigned seen_mask = 0;

/* serial_speed.h: the choice, what Auto found, and the one in use */
static volatile int serial_setting = SS_AUTO, serial_found = 0, serial_speed = 0;

void
dcnow_net_set_serial(int speed, int found) {
    serial_setting = speed;
    serial_found = found;
}

int
dcnow_serial_found(void) {
    return serial_found;
}

int
dcnow_serial_baud(void) {
    return serial_port_is_open() ? ss_baud(serial_speed) : 0;
}

/* The speed in use is not good enough: Auto takes the next slower one from the next connection on. */
static void
serial_too_fast(void) {
    if (serial_setting == SS_AUTO && serial_speed > SS_115200) {
        serial_found = ss_slower(serial_speed);
    }
}

void
dcnow_net_set_interface(int setting) {
    iface_setting = setting;
}

unsigned
dcnow_net_seen(void) {
    return seen_mask;
}

void
dcnow_net_set_dial(const char* number, const char* login, const char* password) {
    snprintf(dial_number, sizeof(dial_number), "%s", number && number[0] ? number : DCNOW_DIAL_NUMBER);
    snprintf(dial_login, sizeof(dial_login), "%s", login && login[0] ? login : DCNOW_DIAL_LOGIN);
    snprintf(dial_password, sizeof(dial_password), "%s", password && password[0] ? password : DCNOW_DIAL_PASSWORD);
}

void
dcnow_net_set_adapter_mode(int mode, const dcnow_isp_t* fixed) {
    isp_mode = mode;
    if (fixed) {
        isp_fixed = *fixed;
    }
}

static mutex_t status_mutex = MUTEX_INITIALIZER;
static dcnow_status_t status = {DCNOW_CONN_IDLE, 0, 0, -1, 0, {{0}}, 0, 0};
static volatile int cancel_requested = 0;
static kthread_t* worker = NULL;
static int net_started = 0;
static dcnow_device_t active_device = DCNOW_DEV_NONE; /* the link in use */
static uint64_t hangup_time = 0; /* guarded by status_mutex */

typedef enum worker_job { JOB_CONNECT, JOB_HANGUP, JOB_AUTOSTART, JOB_LOST } worker_job_t;

static worker_job_t worker_job = JOB_CONNECT;

/* Copies of the settings for the worker, so the UI can drop its own. */
static int adapter_static = 0;
static uint8_t static_ip[4];
static uint8_t static_netmask[4];
static uint8_t static_gateway[4];
static uint8_t static_dns[4];

static void
status_reset(dcnow_conn_state_t state) {
    mutex_lock(&status_mutex);
    status.state = state;
    status.can_cancel = 0;
    status.cooldown_seconds = 0;
    status.counter_line = -1;
    status.count = 0;
    status.hanging_up = 0;
    mutex_unlock(&status_mutex);
}

/* Appends a line, dropping the oldest when the ring is full. A line with a
 * counter gets "(N seconds)" appended by the window every frame. */
static void
status_push(const char* text, int with_counter) {
    mutex_lock(&status_mutex);
    if (status.count == DCNOW_STATUS_LINES) {
        memmove(status.lines[0], status.lines[1], sizeof(status.lines[0]) * (DCNOW_STATUS_LINES - 1));
        status.count--;
        if (status.counter_line == 0) {
            status.counter_line = -1;
        } else if (status.counter_line > 0) {
            status.counter_line--;
        }
    }
    snprintf(status.lines[status.count], DCNOW_STATUS_WIDTH, "%s", text);
    if (with_counter) {
        status.counter_line = status.count;
        status.counter_since = timer_ms_gettime64();
    }
    status.count++;
    mutex_unlock(&status_mutex);
}

/* Rewrites one line in place and stops its counter, used for the OK suffix. */
static void
status_replace(int index, const char* text) {
    mutex_lock(&status_mutex);
    if (index >= 0 && index < status.count) {
        snprintf(status.lines[index], DCNOW_STATUS_WIDTH, "%s", text);
        if (status.counter_line == index) {
            status.counter_line = -1;
        }
    }
    mutex_unlock(&status_mutex);
}

static int
status_last_index(void) {
    int index;
    mutex_lock(&status_mutex);
    index = status.count - 1;
    mutex_unlock(&status_mutex);
    return index;
}

static void
status_set_state(dcnow_conn_state_t state, int can_cancel) {
    mutex_lock(&status_mutex);
    status.state = state;
    status.can_cancel = can_cancel;
    mutex_unlock(&status_mutex);
}

/* Marks the CONNECTING state as a teardown, so the VMU can tell a hang-up from
 * a dial. Every status_reset() and enter_cooldown() clears it. */
static void
mark_hanging_up(void) {
    mutex_lock(&status_mutex);
    status.hanging_up = 1;
    mutex_unlock(&status_mutex);
}

/* Starts the DreamPi cooldown clock without changing the state. */
static void
start_cooldown_clock(void) {
    mutex_lock(&status_mutex);
    hangup_time = timer_ms_gettime64();
    mutex_unlock(&status_mutex);
}

/* Keeps the lines on screen and starts the DreamPi cooldown clock. */
static void
enter_cooldown(void) {
    mutex_lock(&status_mutex);
    status.state = DCNOW_CONN_COOLDOWN;
    status.can_cancel = 0;
    status.counter_line = -1;
    status.hanging_up = 0;
    hangup_time = timer_ms_gettime64();
    mutex_unlock(&status_mutex);
}

/* Failure lines: the header, the reason, and advice when there is any. */
static void
fail(const char* reason, const char* advice) {
    status_reset(DCNOW_CONN_FAILED);
    status_push("Connection failed.", 0);
    status_push(reason, 0);
    if (advice != NULL) {
        status_push(advice, 0);
    }
}

/* Waits while the modem is still training. Returns 1 when it settled, 0 on
 * timeout, -1 when the user canceled. */
static int
wait_for_carrier(void) {
    uint64_t start = timer_ms_gettime64();

    while (modem_is_connecting()) {
        if (cancel_requested) {
            return -1;
        }
        if (timer_ms_gettime64() - start >= DCNOW_DIAL_TIMEOUT_MS) {
            return 0;
        }
        thd_sleep(100);
    }
    return 1;
}

/* The PPP device for the modem, the same shape libppp uses internally. */
static int
ppp_dev_noop(ppp_device_t* self) {
    (void)self;
    return 0;
}

static int
ppp_dev_shutdown(ppp_device_t* self) {
    (void)self;
    if (modem_is_connected()) {
        modem_disconnect();
    }
    modem_shutdown();
    return 0;
}

static int
ppp_dev_tx(ppp_device_t* self, const uint8_t* data, size_t len, uint32_t flags) {
    size_t done = 0;
    int tries = 0;
    (void)self;
    (void)flags;

    while (done < len && tries < 1000) {
        int sent = modem_write_data((unsigned char*)data + done, (int)(len - done));
        if (sent <= 0) {
            tries++;
            thd_pass();
        } else {
            done += (size_t)sent;
        }
    }
    return done == len ? 0 : -1;
}

static const uint8_t*
ppp_dev_rx(ppp_device_t* self, ssize_t* out_len) {
    static uint8_t rb[1024];
    int cnt;
    (void)self;

    cnt = modem_read_data((unsigned char*)rb, 1024);
    if (cnt > 0) {
        *out_len = (ssize_t)cnt;
        return rb;
    }
    *out_len = 0;
    return NULL;
}

static ppp_device_t modem_dev = {
    "modem",       "PPP over Dreamcast Modem", 0,           0,          NULL, &ppp_dev_noop,
    &ppp_dev_noop, &ppp_dev_shutdown,          &ppp_dev_tx, &ppp_dev_rx};

/* libppp's ppp_shutdown() leaves its reader thread running until the phase
 * becomes DEAD, and only ppp_init() writes that. This pair makes it exit. */
static void
ppp_release(void) {
    ppp_shutdown();
    thd_sleep(120);
    if (ppp_init() >= 0) {
        thd_sleep(40);
        ppp_shutdown();
    }
    thd_sleep(240);
}

#define DCNOW_PPP_LCP               0xC021
#define DCNOW_LCP_TERMINATE_REQUEST 5

/* Asks the peer to close the link the PPP way with an LCP Terminate-Request,
 * so pppd on DreamPi exits at once instead of waiting for a carrier drop its
 * modem may never report. libppp ignores an ack for a request it did not send. */
static void
ppp_terminate(void) {
    static uint8_t id = 0x40;
    uint8_t request[4];

    for (int i = 0; i < 2; i++) {
        request[0] = DCNOW_LCP_TERMINATE_REQUEST;
        request[1] = id++;
        request[2] = 0;
        request[3] = 4; /* length of the whole packet, high byte first */
        ppp_send(request, sizeof(request), DCNOW_PPP_LCP);
        thd_sleep(300);
    }
    thd_sleep(400);
}

/* KOS 2.2's net_init() gives up without setting anything up (no network thread, no sockets, no TCP or UDP) when it
 * finds no device at that moment; 2.1 started the stack regardless. PPP (serial cable, modem) registers its device
 * only after the stack is up, so the stack never came up for it. A stand-in device that is always there is found
 * instead, and taken out again right after. Its address is set, so net_init() asks no DHCP server through it. */
static int
stub_if_ok(netif_t* self) {
    (void)self;
    return 0;
}

static int
stub_if_tx(netif_t* self, const uint8* data, int len, int blocking) {
    (void)self, (void)data, (void)len, (void)blocking;
    return NETIF_TX_ERROR;
}

static int
stub_if_set_flags(netif_t* self, uint32 flags_and, uint32 flags_or) {
    self->flags = (self->flags & flags_and) | flags_or;
    return 0;
}

static int
stub_if_set_mc(netif_t* self, const uint8* list, int count) {
    (void)self, (void)list, (void)count;
    return 0;
}

static netif_t stub_if;

static void
start_stack_without_device(void) {
    memset(&stub_if, 0, sizeof(stub_if));
    stub_if.name = "stub";
    stub_if.descr = "openMenu stand-in";
    stub_if.flags = NETIF_NOETH;
    stub_if.mtu = 1500;
    stub_if.ip_addr[0] = 127, stub_if.ip_addr[3] = 1;
    stub_if.if_detect = stub_if_ok;
    stub_if.if_init = stub_if_ok;
    stub_if.if_shutdown = stub_if_ok;
    stub_if.if_start = stub_if_ok;
    stub_if.if_stop = stub_if_ok;
    stub_if.if_tx = stub_if_tx;
    stub_if.if_tx_commit = stub_if_ok;
    stub_if.if_rx_poll = stub_if_ok;
    stub_if.if_set_flags = stub_if_set_flags;
    stub_if.if_set_mc = stub_if_set_mc;
    if (net_reg_device(&stub_if) < 0) {
        return;
    }
    net_init(0);
    net_unreg_device(&stub_if);
    if (net_default_dev == &stub_if) {
        net_set_default(NULL);
    }
}

/* A device registered after the stack started (a W5500 after a serial attempt or a Retry: w5500_net_release()
 * takes it out of KOS) is never looked at by net_init() again: start it the way net_init() does. */
static void
start_late_devices(void) {
    netif_t* cur;

    LIST_FOREACH(cur, &net_if_list, if_list) {
        if ((cur->flags & NETIF_RUNNING) || cur == &stub_if || (cur->name && !strcmp(cur->name, "ppp"))) {
            continue;
        }
        if (cur->if_detect(cur) < 0 || cur->if_init(cur) < 0) {
            continue;
        }
        if (cur->if_start(cur) < 0) {
            cur->if_shutdown(cur);
            continue;
        }
        if (net_default_dev == NULL) {
            net_set_default(cur);
        }
    }
}

static void
ensure_net_started(void) {
    if (!net_started) {
        /* -1 with no default device: no device was found and nothing was set up (a failed DHCP request also
         * returns -1, but with the stack up and the device in place) */
        if (net_init(0) < 0 && net_default_dev == NULL) {
            start_stack_without_device();
        }
        net_started = 1;
    } else {
        start_late_devices();
    }
}

static void
modem_hangup(void) {
    modem_disconnect();
    modem_shutdown();
}

/* The dial-up links: both reach DreamPi with PPP and take its cooldown between calls. */
static int
dialup_link(void) {
    return active_device == DCNOW_DEV_MODEM || active_device == DCNOW_DEV_SERIAL;
}

/* Drops the line under PPP: the modem hangs up, the serial port goes back to KOS (DreamPi's pppd ends on the LCP
 * terminate or its echo timeout and listens for AT again). */
static void
link_close(void) {
    if (active_device == DCNOW_DEV_MODEM) {
        modem_hangup();
    } else {
        serial_port_close(); /* a no-op when the port is not open */
    }
}

/* Ends a dial the user has given up on. Returns 1 when it did. A number that
 * already went out gets the cooldown, since the DreamPi may have answered. */
static int
cancel_now(int dialed) {
    if (!cancel_requested) {
        return 0;
    }
    link_close();
    status_reset(DCNOW_CONN_CANCELED);
    status_push("Dial canceled.", 0);
    if (dialed) {
        start_cooldown_clock();
    }
    return 1;
}

static void
run_modem(void) {
    char line[DCNOW_STATUS_WIDTH];
    int rc;

    modem_was_used = 1;
    status_set_state(DCNOW_CONN_CONNECTING, 1);
    status_push("Initializing modem...", 0);
    if (!modem_init()) {
        fail("Modem did not respond (modem -1).", "Power off and check the modem is seated.");
        return;
    }
    status_replace(status_last_index(), "Initializing modem... OK");
    modem_set_mode(MODEM_MODE_REMOTE, DCNOW_MODEM_SPEED);
    if (cancel_now(0)) {
        return;
    }

    snprintf(line, sizeof(line), "Dialing %s...", dial_number);
    status_push(line, 0);
    if (!modem_dial(dial_number)) {
        modem_shutdown();
        fail("Dialing failed (modem -3).", NULL);
        return;
    }
    snprintf(line, sizeof(line), "Dialing %s... OK", dial_number);
    status_replace(status_last_index(), line);

    status_push("Modem: Negotiating", 1);
    rc = wait_for_carrier();
    if (rc < 0) {
        cancel_now(1);
        return;
    }
    if (rc == 0) {
        modem_hangup();
        fail("No carrier after 90 seconds (modem -4).", "Check DreamPi and the phone cable.");
        start_cooldown_clock();
        return;
    }
    if (!modem_is_connected()) {
        modem_hangup();
        fail("No carrier, handshake failed (modem -5).", "Check DreamPi and the phone cable.");
        start_cooldown_clock();
        return;
    }
    status_replace(status_last_index(), "Modem: Connected");

    /* From here on the dial cannot be interrupted. */
    status_set_state(DCNOW_CONN_CONNECTING, 0);
    ensure_net_started();
    if (ppp_init() < 0) {
        modem_hangup();
        fail("PPP negotiation failed (ppp -1).", "Check DreamPi login and password.");
        start_cooldown_clock();
        return;
    }
    ppp_set_device(&modem_dev);
    ppp_set_login(dial_login, dial_password);
    status_push("PPP: Negotiating", 1);
    if (ppp_connect() != 0) {
        ppp_release();
        modem_hangup();
        fail("PPP negotiation failed (ppp -1).", "Check DreamPi login and password.");
        start_cooldown_clock();
        return;
    }
    status_replace(status_last_index(), "PPP: Connected");
    dcnow_presence_lookup();
    status_set_state(DCNOW_CONN_ONLINE, 0);
}

/* ---- Serial cable to DreamPi 2.0+ ----
 * DreamPi watches its USB-serial port for Hayes commands: it answers every AT line with OK and a dial (ATD...) of an
 * ordinary number with "CONNECT 115200", closes the port and starts pppd on it five seconds later (crtscts, PAP with
 * any login). This is what Alien Front Online and the browsers' serial option do, and the same number and login as
 * the modem dial. */
#define SERIAL_PROBE_TRIES   4
#define SERIAL_PROBE_MS      600
#define SERIAL_FOLLOW_TRIES  8   /* a DC-PicoLink needs 0.8 to 2 s of ATs to measure a new speed */
#define SERIAL_FOLLOW_MS     350
#define SERIAL_ECHO_TESTS    2
#define SERIAL_CONNECT_MS    10000
#define SERIAL_TX_TIMEOUT_MS 2000

static int
ppp_serial_shutdown(ppp_device_t* self) {
    (void)self;
    return 0; /* the port is closed by link_close(), after the LCP terminate went out */
}

static int
ppp_serial_tx(ppp_device_t* self, const uint8_t* data, size_t len, uint32_t flags) {
    (void)self;
    (void)flags;
    return serial_port_write(data, len, SERIAL_TX_TIMEOUT_MS);
}

static const uint8_t*
ppp_serial_rx(ppp_device_t* self, ssize_t* out_len) {
    static uint8_t rb[1024];
    size_t cnt;
    (void)self;

    cnt = serial_port_read(rb, sizeof(rb));
    *out_len = (ssize_t)cnt;
    return cnt > 0 ? rb : NULL;
}

static ppp_device_t serial_dev = {"scif", "PPP over Dreamcast Serial Port", 0, 0, NULL, &ppp_dev_noop,
                                  &ppp_dev_noop, &ppp_serial_shutdown, &ppp_serial_tx, &ppp_serial_rx};

/* A serial link has no carrier line: the PPP automaton leaving the network phase (DreamPi's pppd ended, or LCP
 * echoes went unanswered) is the lost carrier. A protocol entry with no packets of its own watches the phases. */
static volatile int serial_lost = 0;

static int
watch_shutdown(ppp_protocol_t* self) {
    ppp_del_protocol(self);
    return 0;
}

/* Code 0 is no protocol, so nothing arrives here; a frame that claims it is rejected as libppp would. */
static int
watch_input(ppp_protocol_t* self, const uint8_t* buf, size_t len) {
    (void)self;
    return ppp_lcp_send_proto_reject(0, buf, len);
}

static void
watch_phase(ppp_protocol_t* self, int oldp, int newp) {
    (void)self;
    if (oldp == PPP_PHASE_NETWORK && newp != PPP_PHASE_NETWORK) {
        serial_lost = 1;
    }
}

static ppp_protocol_t phase_watch = {PPP_PROTO_ENTRY_INIT, "watch", 0, NULL, NULL, &watch_shutdown, &watch_input,
                                     &watch_phase, NULL};

/* For ss_pick(): does the other end answer at this speed, and above 115200 does a stream of lines come back whole? */
static int
serial_try(int speed, void* user) {
    static const char* const ok[] = {"OK"};
    const int fast = speed > SS_115200;
    const int tries = fast ? SERIAL_FOLLOW_TRIES : SERIAL_PROBE_TRIES;
    int* line_at = (int*)user;
    char line[64];

    if (cancel_requested) {
        return 0;
    }
    if (fast || *line_at >= 0) {
        snprintf(line, sizeof(line), "Serial: trying %s...", ss_name(speed));
        if (*line_at >= 0) {
            status_replace(*line_at, line);
        } else {
            status_push(line, 0);
            *line_at = status_last_index();
        }
    }
    serial_port_set_baud(ss_baud(speed));
    serial_speed = speed;
    (void)serial_port_write((const uint8_t*)"\r", 1, 100); /* ends what the other end took from the speed before for a line */
    for (int i = 0;; i++) {
        if (i == tries || cancel_requested) {
            return 0;
        }
        if (serial_port_command("AT", ok, 1, fast ? SERIAL_FOLLOW_MS : SERIAL_PROBE_MS, &cancel_requested, NULL, 0) == 0) {
            break;
        }
    }
    if (fast && serial_setting == SS_AUTO) { /* a speed chosen by hand is used when it answers */
        (void)serial_port_command("ATZ", ok, 1, SERIAL_PROBE_MS, &cancel_requested, NULL, 0); /* echo on */
        for (int i = 0; i < SERIAL_ECHO_TESTS; i++) {
            if (serial_port_echo_test(&cancel_requested) != 1) {
                return 0;
            }
        }
        return serial_port_stream_test(&cancel_requested) == 1;
    }
    return 1;
}

/* Asks the serial port for DreamPi. Returns 1 when it answered (the port stays open, at the speed to use), 0 when not (closed again). */
static int
serial_probe(void) {
    int line_at = -1, speed;

    (void)w5500_net_release();
    w5500_net_wait_quiet(500); /* a DC-PicoLink cable moves the pins back to serial after the SPI traffic stops (the chip's probe or the SD card counts too) */
    if (serial_port_open(ss_baud(serial_setting != SS_AUTO ? serial_setting : SS_115200)) < 0) {
        return 0;
    }
    w5500_net_share_with_sd(); /* an SD card access pauses the serial link meanwhile (serial_port_sd_enter) */
    /* A DC-PicoLink cable goes back to serial about 200 ms after the Dreamcast lets go of the CTS line, which the SPI
     * clock (SD card, W5500) drove until the port opened just now: an AT before that is lost. */
    thd_sleep(300);
    speed = ss_pick(serial_setting, serial_found, serial_try, &line_at);
    if (speed && !cancel_requested) {
        if (line_at >= 0) {
            char line[64];
            snprintf(line, sizeof(line), "Serial: %s baud", ss_name(speed));
            status_replace(line_at, line);
        }
        if (serial_setting == SS_AUTO) {
            serial_found = speed;
        }
        return 1;
    }
    {
        /* what the port saw, for a report: nothing at all, garbage (speed), or CTS held off */
        uint32_t rx, errs, blocked;
        char line[64];
        serial_port_stats(&rx, &errs, &blocked);
        snprintf(line, sizeof(line), "Serial: no OK (got %u B, %u err, CTS off %u)", (unsigned)rx, (unsigned)errs,
                 (unsigned)blocked);
        status_push(line, 0);
    }
    serial_port_close();
    return 0;
}

/* The port is open and DreamPi answered the probe. */
static void
run_serial(void) {
    static const char* const init_replies[] = {"OK", "ERROR"};
    static const char* const dial_replies[] = {"CONNECT", "NO CARRIER", "BUSY", "NO DIALTONE", "NO DIAL TONE",
                                               "NO ANSWER", "ERROR"};
    char line[DCNOW_STATUS_WIDTH];
    char reply[32];
    int rc;

    active_device = DCNOW_DEV_SERIAL;
    status_set_state(DCNOW_CONN_CONNECTING, 1);
    status_push("Serial: DreamPi answered", 0);
    /* the init string the browsers send before dialing, harmless to DreamPi (which only says OK) */
    (void)serial_port_command("ATZ", init_replies, 2, 1000, &cancel_requested, NULL, 0);
    if (cancel_now(0)) {
        return;
    }

    snprintf(line, sizeof(line), "Dialing %s over serial...", dial_number);
    status_push(line, 0);
    {
        char dial_cmd[32];
        snprintf(dial_cmd, sizeof(dial_cmd), "ATDT%s", dial_number);
        rc = serial_port_command(dial_cmd, dial_replies, 7, SERIAL_CONNECT_MS, &cancel_requested, reply, sizeof(reply));
    }
    if (rc == -2) {
        cancel_now(1);
        return;
    }
    if (rc != 0) {
        link_close();
        if (rc < 0) {
            fail("No answer to the dial (serial -1).", "Update DreamPi to 2.0 or later.");
        } else {
            snprintf(line, sizeof(line), "DreamPi: %s (serial -2).", reply);
            fail(line, "Check the DreamPi log.");
        }
        start_cooldown_clock();
        return;
    }
    snprintf(line, sizeof(line), "Serial: %s", reply);
    status_replace(status_last_index(), line);

    /* From here on the dial cannot be interrupted. */
    status_set_state(DCNOW_CONN_CONNECTING, 0);
    ensure_net_started();
    if (ppp_init() < 0) {
        link_close();
        fail("PPP negotiation failed (ppp -1).", NULL);
        start_cooldown_clock();
        return;
    }
    serial_lost = 0;
    ppp_add_protocol(&phase_watch);
    ppp_set_device(&serial_dev);
    ppp_set_login(dial_login, dial_password);
    /* DreamPi starts pppd about five seconds after CONNECT; LCP keeps asking until it does */
    status_push("PPP: Negotiating", 1);
    if (ppp_connect() != 0) {
        ppp_release();
        link_close();
        fail("PPP negotiation failed (ppp -1).", serial_setting == SS_AUTO && serial_speed > SS_115200 ? "Connect again: it will go slower."
                                                                                                       : "Check the cable's RTS and CTS lines.");
        serial_too_fast();
        start_cooldown_clock();
        return;
    }
    serial_lost = 0;
    status_replace(status_last_index(), "PPP: Connected");
    dcnow_presence_lookup();
    status_set_state(DCNOW_CONN_ONLINE, 0);
}

/* Is this way there? The expansion port's answer (modem, BBA, LAN adapter: one of them) is the boot probe's; the W5500 asks its chip (with an
 * SD card on the same pins they take turns: w5500_net_share_with_sd); the serial cable asks DreamPi (and stays open when it answers). */
static int
probe_way(dcnow_device_t dev) {
    switch (dev) {
        case DCNOW_DEV_BBA:
        case DCNOW_DEV_LAN:
        case DCNOW_DEV_MODEM: return dcnow_detect_device() == dev;
        case DCNOW_DEV_W5500:
            if (sd_savefile_available()) {
                w5500_net_share_with_sd(); /* the SD card and the W5500 take turns on the pins (a DC-PicoLink serves both) */
            }
            return w5500_net_probe();
        case DCNOW_DEV_SERIAL: return serial_probe();
        default: return 0;
    }
}

static void run_adapter(void);
static void take_isp(const dcnow_isp_t* isp);
static int known_isp_valid;

/* The adapter's network settings: the Settings page's own choice (DHCP or a fixed address) or else the console's. */
static void
adapter_settings(void) {
    dcnow_isp_t isp;
    if (isp_mode == 1) {
        memset(&isp, 0, sizeof(isp));
        take_isp(&isp);
    } else if (isp_mode == 2) {
        isp = isp_fixed;
        isp.ethernet_static = 1;
        take_isp(&isp);
    } else if (!known_isp_valid) {
        dcnow_read_isp(&isp);
        take_isp(&isp);
    }
}

/* Asks every way whether it is there (the interface test). Only while no connection is up or coming up: the serial probe takes the port. Worker thread. */
unsigned
dcnow_net_probe_all(void) {
    static const dcnow_device_t ways[] = {DCNOW_DEV_BBA, DCNOW_DEV_LAN, DCNOW_DEV_W5500, DCNOW_DEV_SERIAL, DCNOW_DEV_MODEM};
    unsigned mask = 0;

    cancel_requested = 0;
    for (unsigned i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
        if (probe_way(ways[i])) {
            mask |= netsel_bit(ways[i]);
            if (ways[i] == DCNOW_DEV_SERIAL) {
                serial_port_close();
            } else if (ways[i] == DCNOW_DEV_W5500) {
                w5500_net_unregister(); /* gives the pins back; nothing was registered */
            }
        }
    }
    seen_mask |= mask;
    return mask;
}

/* Connects by the way the Connection setting names, or by the fastest one that answers (netsel.h order). Each way is probed in turn;
 * the first that is there is used and a failure after that is its own (the network stack is up by then, so no hop to a slower way). */
static void
run_chosen(void) {
    unsigned tried = 0;
    int setting = iface_setting;
    char line[DCNOW_STATUS_WIDTH];
    dcnow_device_t d;

    status_set_state(DCNOW_CONN_CONNECTING, 1);
    while ((d = netsel_next(setting, tried)) != DCNOW_DEV_NONE) {
        int found;
        tried |= netsel_bit(d);
        snprintf(line, sizeof(line), "Looking for %s...", dcnow_device_short_name(d));
        status_push(line, 0);
        found = probe_way(d);
        if (cancel_requested) {
            if (found && d == DCNOW_DEV_SERIAL) {
                serial_port_close();
            }
            active_device = DCNOW_DEV_NONE;
            status_reset(DCNOW_CONN_CANCELED);
            status_push("Dial canceled.", 0);
            return;
        }
        snprintf(line, sizeof(line), "Looking for %s... %s", dcnow_device_short_name(d), found ? "found" : "no");
        status_replace(status_last_index(), line);
        if (!found) {
            continue;
        }
        seen_mask |= netsel_bit(d);
        active_device = d;
        switch (d) {
            case DCNOW_DEV_SERIAL: run_serial(); break;
            case DCNOW_DEV_MODEM:
                status_reset(DCNOW_CONN_CONNECTING);
                run_modem();
                break;
            case DCNOW_DEV_W5500:
                if (w5500_net_register() < 0) {
                    fail("The W5500 stopped answering (w5500 -1).", "Check the adapter's seating.");
                    return;
                }
                adapter_settings();
                run_adapter();
                break;
            default:
                adapter_settings();
                run_adapter();
                break;
        }
        return;
    }
    active_device = DCNOW_DEV_NONE;
    if (setting == NETSEL_AUTO) {
        fail("No network adapter, W5500, DreamPi or modem", "found (a serial cable needs DreamPi 2.0+).");
    } else {
        snprintf(line, sizeof(line), "%s not found.", netsel_setting_name(setting));
        fail(line, "Change Connection to Auto, or check it.");
    }
}

/* Fills in the fixed address before the stack starts, so net_init() skips its
 * DHCP request. */
static void
apply_static_address(void) {
    netif_t* cur;

    LIST_FOREACH(cur, &net_if_list, if_list) {
        memcpy(cur->ip_addr, static_ip, 4);
        memcpy(cur->netmask, static_netmask, 4);
        memcpy(cur->gateway, static_gateway, 4);
        memcpy(cur->dns, static_dns, 4);
        for (int i = 0; i < 4; i++) {
            cur->broadcast[i] = (uint8_t)(static_ip[i] | (uint8_t)~static_netmask[i]);
        }
    }
}

static void
run_adapter(void) {
    char line[DCNOW_STATUS_WIDTH];
    int start_line;
    int dhcp_line = -1;

    status_set_state(DCNOW_CONN_CONNECTING, 0);
    status_push("Starting network...", 0);
    start_line = status_last_index();
    if (!net_started) {
        if (adapter_static) {
            apply_static_address();
        } else {
            /* net_init() runs the DHCP request itself and blocks for up to 60 s,
             * so the counter for it is announced before the call. */
            status_push("DHCP: Requesting an address", 1);
            dhcp_line = status_last_index();
        }
    } else {
        /* The stack is up already: a device registered since (a W5500 after a Retry) is started here */
        ensure_net_started();
        if (adapter_static) {
            apply_static_address();
        } else if (net_default_dev != NULL && net_default_dev->ip_addr[0] == 0) {
            /* A Retry after a failed lease: only DHCP runs again. */
            status_push("DHCP: Requesting an address", 1);
            dhcp_line = status_last_index();
            net_dhcp_request(0);
        }
    }
    ensure_net_started();

    if (net_default_dev == NULL) {
        fail("Network did not start (net -1).", NULL);
        return;
    }
    status_replace(start_line, "Starting network... OK");
    if (net_default_dev->ip_addr[0] == 0) {
        fail("DHCP: No answer after 60 seconds.", "Check the cable and the router.");
        return;
    }
    if (!adapter_static) {
        snprintf(line, sizeof(line), "DHCP: Address %d.%d.%d.%d", net_default_dev->ip_addr[0],
                 net_default_dev->ip_addr[1], net_default_dev->ip_addr[2], net_default_dev->ip_addr[3]);
        if (dhcp_line >= 0) {
            status_replace(dhcp_line, line);
        } else {
            status_push(line, 0);
        }
    }
    dcnow_presence_lookup();
    status_set_state(DCNOW_CONN_ONLINE, 0);
}

static void
run_hangup(void) {
    status_push("Hanging up...", 0);
    ppp_terminate();
    ppp_release();
    link_close();
    net_default_dev = NULL;
    status_replace(status_last_index(), "Hanging up... OK");
    enter_cooldown();
}

/* The settings the engine last connected with, for a window opened while the
 * link is up or coming up. */
static dcnow_isp_t known_isp;
static int known_isp_valid = 0;

static void
take_isp(const dcnow_isp_t* isp) {
    mutex_lock(&status_mutex);
    known_isp = *isp;
    known_isp_valid = 1;
    mutex_unlock(&status_mutex);
    adapter_static = isp->ethernet_static;
    memcpy(static_ip, isp->ip, 4);
    memcpy(static_netmask, isp->netmask, 4);
    memcpy(static_gateway, isp->gateway, 4);
    memcpy(static_dns, isp->dns, 4);
}

static void
run_autostart(void) {
    dcnow_conn_state_t state;

    run_chosen();
    mutex_lock(&status_mutex);
    state = status.state; /* not dcnow_conn_poll(): that is for the main thread */
    mutex_unlock(&status_mutex);
    if (state == DCNOW_CONN_FAILED && active_device == DCNOW_DEV_NONE) {
        status_reset(DCNOW_CONN_IDLE); /* nothing is fitted: no failure to show at start-up */
    }
}

/* The carrier went away under a live link. Tears it down without the LCP
 * request, which has nobody to hear it. */
static void
run_lost(void) {
    online_time_sync_abort();
    dcnow_fetch_clear();
    ppp_release();
    link_close();
    net_default_dev = NULL;
    fail("Connection lost.", NULL);
    start_cooldown_clock();
}

static void*
worker_main(void* param) {
    (void)param;
    thd_set_prio(thd_get_current(), PRIO_DEFAULT + 4); /* below the menu: a connection or a fetch never takes the frame's time */
    switch (worker_job) {
        case JOB_HANGUP: run_hangup(); break;
        case JOB_AUTOSTART: run_autostart(); break;
        case JOB_LOST: run_lost(); break;
        default: run_chosen(); break;
    }
    return NULL;
}

static void
finish_worker(void) {
    if (worker != NULL) {
        thd_join(worker, NULL);
        worker = NULL;
    }
}

int
dcnow_conn_start(dcnow_device_t dev, const dcnow_isp_t* isp) {
    dcnow_status_t snap;

    dcnow_conn_poll(&snap);
    if (snap.state == DCNOW_CONN_CONNECTING || snap.state == DCNOW_CONN_ONLINE || snap.state == DCNOW_CONN_COOLDOWN
        || snap.cooldown_seconds > 0) {
        return -1;
    }
    finish_worker();

    take_isp(isp);

    active_device = dev;
    worker_job = JOB_CONNECT;
    cancel_requested = 0;
    status_reset(DCNOW_CONN_CONNECTING);
    worker = thd_create(false, worker_main, NULL);
    if (worker == NULL) {
        fail("Network did not start (net -1).", NULL);
        return -1;
    }
    return 0;
}

void
dcnow_conn_autostart(void) {
    dcnow_status_t snap;

    dcnow_conn_poll(&snap);
    if (snap.state != DCNOW_CONN_IDLE) {
        return;
    }
    finish_worker();
    worker_job = JOB_AUTOSTART;
    cancel_requested = 0;
    status_reset(DCNOW_CONN_CONNECTING);
    worker = thd_create(false, worker_main, NULL);
    if (worker == NULL) {
        fail("Network did not start (net -1).", NULL);
    }
}

int
dcnow_conn_isp(dcnow_isp_t* out) {
    int valid;

    mutex_lock(&status_mutex);
    valid = known_isp_valid;
    if (valid) {
        *out = known_isp;
    }
    mutex_unlock(&status_mutex);
    return valid;
}

void
dcnow_conn_cancel(void) {
    cancel_requested = 1;
}

void
dcnow_conn_disconnect(void) {
    dcnow_status_t snap;

    /* The window offers Disconnect only when online, so the join below
     * returns at once. */
    cancel_requested = 1;
    online_time_sync_abort();
    dcnow_fetch_clear();
    finish_worker();
    dcnow_conn_poll(&snap);
    /* The poll itself may have started the lost-link job. */
    finish_worker();
    dcnow_conn_poll(&snap);
    if (dialup_link() && snap.state == DCNOW_CONN_ONLINE) {
        status_reset(DCNOW_CONN_CONNECTING);
        mark_hanging_up();
        worker_job = JOB_HANGUP;
        worker = thd_create(false, worker_main, NULL);
        if (worker == NULL) {
            run_hangup();
        }
        return;
    }
    /* An adapter keeps its link and only forgets the status. Any other state
     * is a dial that failed or was canceled, and keeps its lines. */
    if (snap.state == DCNOW_CONN_ONLINE) {
        status_reset(DCNOW_CONN_IDLE);
    }
}

/* A dial past the point where Cancel is honored goes online first and is
 * hung up on the next frame. */
void
dcnow_conn_tick(void) {
    dcnow_status_t snap;

    static unsigned ticks;
    if ((++ticks & 255) == 0 && dcnow_serial_baud() > 0) { /* more than one bad byte in 2000 breaks too many packets */
        uint32_t rx, errs, blocked;
        serial_port_stats(&rx, &errs, &blocked);
        if (errs > 20 && errs > rx / 2000 && serial_found == serial_speed) {
            serial_too_fast();
        }
    }
    if (sf_dcnow[0] != DCNOW_OFF) {
        return;
    }
    dcnow_conn_poll(&snap);
    if (snap.state == DCNOW_CONN_ONLINE) {
        dcnow_conn_disconnect();
    } else if (snap.state == DCNOW_CONN_CONNECTING && snap.can_cancel) {
        dcnow_conn_cancel();
    }
}

void
dcnow_conn_poll(dcnow_status_t* out) {
    uint64_t since;

    mutex_lock(&status_mutex);
    *out = status;
    since = hangup_time;
    mutex_unlock(&status_mutex);

    /* A modem link that lost its carrier is torn down on the worker. The
     * worker wrote active_device before it published ONLINE under the mutex,
     * and the copy above took that mutex, so the read here is ordered. */
    if (out->state == DCNOW_CONN_ONLINE
        && ((active_device == DCNOW_DEV_MODEM && !modem_is_connected())
            || (active_device == DCNOW_DEV_SERIAL && serial_lost))
        && worker_job != JOB_LOST) {
        finish_worker();
        worker_job = JOB_LOST;
        status_reset(DCNOW_CONN_CONNECTING);
        mark_hanging_up();
        out->state = DCNOW_CONN_CONNECTING;
        out->count = 0;
        out->counter_line = -1;
        out->hanging_up = 1;
        worker = thd_create(false, worker_main, NULL);
        if (worker == NULL) {
            run_lost();
            dcnow_conn_poll(out);
        }
    }

    /* The cooldown counts down on the caller's clock. After a hang-up the window
     * empties when it ends. After a failure or a cancel the lines stay. */
    out->cooldown_seconds = 0;
    if (since != 0) {
        uint64_t elapsed = timer_ms_gettime64() - since;
        if (elapsed < DCNOW_COOLDOWN_MS) {
            out->cooldown_seconds = (int)((DCNOW_COOLDOWN_MS - elapsed + 999) / 1000);
        } else {
            mutex_lock(&status_mutex);
            hangup_time = 0;
            mutex_unlock(&status_mutex);
            if (out->state == DCNOW_CONN_COOLDOWN) {
                status_reset(DCNOW_CONN_IDLE);
                out->state = DCNOW_CONN_IDLE;
                out->count = 0;
            }
        }
    }
}

int
dcnow_conn_address(uint8_t ip[4]) {
    if (net_default_dev == NULL || net_default_dev->ip_addr[0] == 0) {
        return 0;
    }
    memcpy(ip, net_default_dev->ip_addr, 4);
    return 1;
}

/* KOS compares a candidate port in host order against the ports it stored in
 * network order, so every unbound UDP socket lands on port 1024 while another
 * one is open, and the replies go to whichever socket comes first. */
static mutex_t udp_mutex = MUTEX_INITIALIZER;

void
dcnow_udp_lock(void) {
    mutex_lock(&udp_mutex);
}

void
dcnow_udp_unlock(void) {
    mutex_unlock(&udp_mutex);
}

#define DNS_PORT       53
#define DNS_ATTEMPTS   4
#define DNS_WAIT_MS    1500
#define DNS_POLL_MS    10
#define DNS_HEADER_LEN 12
#define DNS_NAME_MAX   255
#define DNS_REPLY_MAX  512
#define DNS_TYPE_A     1
#define DNS_CLASS_IN   1

/* Writes a query for the A record of host into out. Returns its length, or 0
 * when the name is not usable. */
static int
dns_build_query(const char* host, uint16_t id, uint8_t* out, size_t out_len) {
    size_t o = DNS_HEADER_LEN;
    const char* label = host;

    memset(out, 0, DNS_HEADER_LEN);
    out[0] = (uint8_t)(id >> 8);
    out[1] = (uint8_t)id;
    out[2] = 0x01; /* Recursion desired. */
    out[5] = 1;    /* One question. */
    for (;;) {
        const char* dot = strchr(label, '.');
        size_t len = dot != NULL ? (size_t)(dot - label) : strlen(label);

        if (len == 0 || len > 63 || o + 1 + len + 1 + 4 > out_len) {
            return 0;
        }
        out[o++] = (uint8_t)len;
        memcpy(out + o, label, len);
        o += len;
        if (dot == NULL) {
            break;
        }
        label = dot + 1;
    }
    out[o++] = 0;
    out[o++] = 0;
    out[o++] = DNS_TYPE_A;
    out[o++] = 0;
    out[o++] = DNS_CLASS_IN;
    return (int)o;
}

/* Steps over a name that may end in a compression pointer. Returns the offset
 * after it, or -1 when the packet ends first. */
static int
dns_skip_name(const uint8_t* p, int len, int o) {
    while (o < len) {
        int l = p[o];

        if (l == 0) {
            return o + 1;
        }
        if ((l & 0xC0) == 0xC0) {
            return o + 2 <= len ? o + 2 : -1;
        }
        o += 1 + l;
    }
    return -1;
}

/* Checks that the packet answers the query with the given id and copies its
 * first A record into ip. Returns 1 when found, 0 when the packet is not ours,
 * -1 when it is ours but carries an error or no address. */
static int
dns_parse_reply(const uint8_t* p, int len, uint16_t id, uint8_t ip[4]) {
    int questions;
    int answers;
    int o = DNS_HEADER_LEN;

    if (len < DNS_HEADER_LEN || ((p[0] << 8) | p[1]) != id || !(p[2] & 0x80)) {
        return 0;
    }
    if ((p[3] & 0x0F) != 0) {
        return -1;
    }
    questions = (p[4] << 8) | p[5];
    answers = (p[6] << 8) | p[7];
    for (int i = 0; i < questions; i++) {
        o = dns_skip_name(p, len, o);
        if (o < 0 || o + 4 > len) {
            return -1;
        }
        o += 4;
    }
    for (int i = 0; i < answers; i++) {
        int rtype;
        int rclass;
        int rdlen;

        o = dns_skip_name(p, len, o);
        if (o < 0 || o + 10 > len) {
            return -1;
        }
        rtype = (p[o] << 8) | p[o + 1];
        rclass = (p[o + 2] << 8) | p[o + 3];
        rdlen = (p[o + 8] << 8) | p[o + 9];
        o += 10;
        if (o + rdlen > len) {
            return -1;
        }
        if (rtype == DNS_TYPE_A && rclass == DNS_CLASS_IN && rdlen == 4) {
            memcpy(ip, p + o, 4);
            return 1;
        }
        o += rdlen;
    }
    return -1;
}

int
dcnow_tcp_socket(void) {
    static uint16_t next; /* atomic */
    struct sockaddr_in me;
    int fd = net_default_dev != NULL ? socket(AF_INET, SOCK_STREAM, 0) : -1;

    if (fd < 0) {
        return -1;
    }
    memset(&me, 0, sizeof(me));
    me.sin_family = AF_INET;
    memcpy(&me.sin_addr, net_default_dev->ip_addr, 4); /* connect() leaves a bound socket's address alone */
    for (int i = 0; i < 64; i++) {
        /* from another place at each start of the console */
        me.sin_port = htons((uint16_t)(20000 + ((timer_ms_gettime64() / 1000) % 60) * 500 + __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED) % 10000));
        if (bind(fd, (struct sockaddr*)&me, sizeof(me)) == 0) {
            return fd;
        }
    }
    close(fd);
    return -1;
}

static volatile int resolve_abort;

void
dcnow_resolve_abort(int on) {
    resolve_abort = on;
}

/* "192.168.98.1" is an address already: a DNS server has no answer for it. */
static int
numeric_host(const char* host, uint8_t ip[4]) {
    unsigned v[4];
    char rest;

    if (sscanf(host, "%u.%u.%u.%u%c", &v[0], &v[1], &v[2], &v[3], &rest) != 4) {
        return 0;
    }
    for (int i = 0; i < 4; i++) {
        if (v[i] > 255) {
            return 0;
        }
        ip[i] = (uint8_t)v[i];
    }
    return 1;
}

/* The KOS resolver never checks the transaction id and leaves the reply to
 * its repeated query on the wire, where the next lookup takes it as its own
 * answer. */
int
dcnow_resolve(const char* host, int port, struct sockaddr_in* out) {
    static uint16_t next_id = 1; /* guarded by udp_mutex */
    uint8_t query[DNS_HEADER_LEN + DNS_NAME_MAX + 4];
    uint8_t reply[DNS_REPLY_MAX];
    struct sockaddr_in server;
    uint8_t ip[4] = {0};
    uint16_t id;
    int query_len;
    int fd;
    int found = 0;
    int stop = 0;

    if (numeric_host(host, ip)) {
        memset(out, 0, sizeof(*out));
        out->sin_family = AF_INET;
        out->sin_port = htons((uint16_t)port);
        memcpy(&out->sin_addr, ip, 4);
        return 1;
    }
    if (net_default_dev == NULL
        || (net_default_dev->dns[0] == 0 && net_default_dev->dns[1] == 0 && net_default_dev->dns[2] == 0
            && net_default_dev->dns[3] == 0)) {
        return 0;
    }
    memset(&server, 0, sizeof(server));
    server.sin_family = AF_INET;
    server.sin_port = htons(DNS_PORT);
    memcpy(&server.sin_addr, net_default_dev->dns, 4);

    mutex_lock(&udp_mutex);
    id = next_id++;
    query_len = dns_build_query(host, id, query, sizeof(query));
    fd = query_len > 0 ? socket(AF_INET, SOCK_DGRAM, 0) : -1;
    if (fd >= 0) {
        fcntl(fd, F_SETFL, O_NONBLOCK);
        /* Connected, so the stack drops anything not from the server. */
        if (connect(fd, (struct sockaddr*)&server, sizeof(server)) != 0) {
            stop = 1;
        }
        for (int attempt = 0; attempt < DNS_ATTEMPTS && !found && !stop && !resolve_abort; attempt++) {
            uint64_t deadline;

            if (send(fd, query, (size_t)query_len, 0) != (ssize_t)query_len) {
                break;
            }
            deadline = timer_ms_gettime64() + DNS_WAIT_MS;
            while (!found && !stop && !resolve_abort && timer_ms_gettime64() < deadline) {
                ssize_t n = recv(fd, reply, sizeof(reply), 0);
                int rc;

                if (n <= 0) {
                    thd_sleep(DNS_POLL_MS);
                    continue;
                }
                rc = dns_parse_reply(reply, (int)n, id, ip);
                if (rc == 1) {
                    found = 1;
                } else if (rc < 0) {
                    stop = 1;
                }
            }
        }
        close(fd);
    }
    mutex_unlock(&udp_mutex);

    if (found) {
        memset(out, 0, sizeof(*out));
        out->sin_family = AF_INET;
        out->sin_port = htons((uint16_t)port);
        memcpy(&out->sin_addr, ip, 4);
    }
    return found;
}

/* The name the Dreamcast Now! service maps to openMenu. It only has to be
 * looked up, not reached. */
#define DCNOW_PRESENCE_HOST "openmenu.dreamcastforever.com"

void
dcnow_presence_lookup(void) {
    struct sockaddr_in addr;

    dcnow_resolve(DCNOW_PRESENCE_HOST, 0, &addr);
}

static void (*hangup_hook)(void) = NULL;

void
dcnow_net_set_hangup_hook(void (*hook)(void)) {
    hangup_hook = hook;
}

void
dcnow_net_shutdown(void) {
    dcnow_status_t snap;

    dcnow_fetch_abort(); /* first: it may be waiting for the Pi or the web, and the rest of the shutdown waits for it */
    dcnow_conn_poll(&snap);
    if (dialup_link() && (snap.state == DCNOW_CONN_ONLINE || snap.state == DCNOW_CONN_CONNECTING)) {
        if (hangup_hook != NULL) {
            hangup_hook();
        }
    }
    /* Only the modem dial can be interrupted. A launch during the PPP phase
     * waits for the negotiation and the presence lookup to end. */
    cancel_requested = 1;
    /* A lost-link job joins the fetch and the time sync itself. */
    finish_worker();
    online_time_sync_abort();
    dcnow_fetch_abort();
    dcnow_conn_poll(&snap);
    /* The poll itself may have started the lost-link job. */
    finish_worker();
    if (dialup_link() && snap.state == DCNOW_CONN_ONLINE) {
        ppp_terminate();
        ppp_release();
        link_close();
        net_default_dev = NULL;
    }
    serial_port_close(); /* the game gets the port as the BIOS leaves it (a no-op when it was never opened) */
    if (net_started) {
        net_shutdown();
        net_started = 0;
    }
    if (active_device == DCNOW_DEV_BBA) {
        bba_shutdown();
    } else if (active_device == DCNOW_DEV_LAN) {
        la_shutdown();
    }
    if (modem_was_used) {
        /* modem_init() hooks the expansion port interrupt and modem_shutdown()
         * never unhooks it. The BIOS menu path skips the KOS shutdown, so the
         * event has to be disabled here. */
        asic_evt_disable(ASIC_EVT_EXP_8BIT, ASIC_IRQB);
        modem_was_used = 0;
    }
    status_reset(DCNOW_CONN_IDLE);
    dcnow_vmu_release();
}
