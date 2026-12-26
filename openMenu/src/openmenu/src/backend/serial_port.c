/*
 * File: serial_port.c
 * Project: openmenu
 * The rear serial port (SCIF) for PPP to DreamPi. Registers as in KOS's own SCIF driver (kernel/arch/dreamcast/
 * hardware/scif.c), which this replaces while open: KOS's driver latches itself off for good after one write timeout
 * (a cable plugged in after boot would never work), and its debug output would land in the PPP stream.
 */

#include <string.h>

#include <arch/irq.h>
#include <arch/timer.h>
#include <dc/fs_dcload.h>
#include <dc/scif.h>
#include <kos/dbgio.h>
#include <kos/thread.h>

#include "backend/serial_port.h"
#include "backend/serial_speed.h"

#define SCIFREG08(x) (*((volatile uint8_t*)(x)))
#define SCIFREG16(x) (*((volatile uint16_t*)(x)))
#define SCSMR2       SCIFREG16(0xffe80000)
#define SCBRR2       SCIFREG08(0xffe80004)
#define SCSCR2       SCIFREG16(0xffe80008)
#define SCFTDR2      SCIFREG08(0xffe8000C)
#define SCFSR2       SCIFREG16(0xffe80010)
#define SCFRDR2      SCIFREG08(0xffe80014)
#define SCFCR2       SCIFREG16(0xffe80018)
#define SCFDR2       SCIFREG16(0xffe8001C)
#define SCSPTR2      SCIFREG16(0xffe80020)
#define SCLSR2       SCIFREG16(0xffe80024)
#define IPRC         SCIFREG16(0xffd0000c)

#define RING_SIZE 8192

static uint8_t ring[RING_SIZE];
static volatile int ring_head = 0, ring_tail = 0, ring_count = 0, ring_paused = 0;
static int port_open = 0;
static int port_baud = 0;
static volatile int sd_suspended = 0; /* the SD card has the pins (serial_port_sd_enter) */
static volatile uint32_t stat_rx, stat_err, stat_tx_blocked; /* since the port was opened (serial_port_stats) */
static volatile uint64_t err_from; /* errors count from this time on: right after the SD card had the pins they mean nothing */

static void
ring_push(uint8_t c) {
    stat_rx++;
    if (ring_count >= RING_SIZE) {
        return; /* full: the byte is lost, PPP's checksum drops the frame */
    }
    ring[ring_head] = c;
    ring_head = (ring_head + 1) % RING_SIZE;
    ring_count++;
    if (!ring_paused && RING_SIZE - ring_count < 64) {
        ring_paused = 1;
        SCSPTR2 = 0x20; /* hold the peer, as KOS does */
    }
}

static void
drain_fifo(void) {
    while (SCFDR2 & 0x1f) {
        ring_push(SCFRDR2);
    }
    SCFSR2 &= ~0x03; /* RDF, DR */
}

static void
rx_irq(irq_t src, irq_context_t* cxt, void* data) {
    (void)src;
    (void)cxt;
    (void)data;
    drain_fifo();
}

static void
err_irq(irq_t src, irq_context_t* cxt, void* data) {
    (void)src;
    (void)cxt;
    (void)data;
    if (timer_ms_gettime64() >= err_from) {
        stat_err++;
    }
    if (SCFSR2 & 0x9c) { /* ER, BRK, FER, PER: keep what is in the FIFO, clear the flags */
        drain_fifo();
        SCFSR2 &= ~0x9c;
    }
    if (SCLSR2 & 0x01) { /* overrun */
        SCLSR2 = 0;
    }
}

int
serial_port_open(int baud) {
    int irq_state;

    if (port_open) {
        return 0;
    }
    if (*DCLOADMAGICADDR == DCLOADMAGICVALUE && dcload_type == DCLOAD_TYPE_SER) {
        return -1; /* a dcload-serial session lives on this port */
    }
    dbgio_disable();
    port_baud = baud;
    sd_suspended = 0;

    irq_state = irq_disable();
    SCSCR2 = 0;    /* everything off, internal clock */
    SCFCR2 = 0x06; /* FIFOs in reset */
    SCSMR2 = 0;    /* 8N1, P0 clock */
    SCBRR2 = (uint8_t)ss_divider(baud);
    irq_restore(irq_state);
    thd_sleep(10); /* let the port settle; sleeping, not a busy loop: the menu thread must get the CPU at each frame */

    ring_head = ring_tail = ring_count = ring_paused = 0;
    stat_rx = stat_err = stat_tx_blocked = 0;
    err_from = 0;
    irq_state = irq_disable();
    SCFCR2 = 0x48; /* out of reset, RTS/CTS (MCE), receive trigger at 4 */
    SCSPTR2 = 0;
    (void)SCFSR2;
    SCFSR2 = 0x60;
    (void)SCLSR2;
    SCLSR2 = 0;
    irq_set_handler(EXC_SCIF_ERI, err_irq, NULL);
    irq_set_handler(EXC_SCIF_BRI, err_irq, NULL);
    irq_set_handler(EXC_SCIF_RXI, rx_irq, NULL);
    IPRC |= 0x000e << 4;
    SCSCR2 = 0x30 | 0x48; /* TE, RE, receive and receive-error interrupts */
    irq_restore(irq_state);
    thd_sleep(10); /* let the port settle; sleeping, not a busy loop: the menu thread must get the CPU at each frame */
    port_open = 1;
    serial_port_discard();
    return 0;
}

void
serial_port_close(void) {
    int irq_state;

    if (!port_open) {
        return;
    }
    sd_suspended = 0;
    irq_state = irq_disable();
    SCSCR2 &= ~0x48;
    IPRC &= ~(0x000e << 4);
    irq_set_handler(EXC_SCIF_ERI, NULL, NULL);
    irq_set_handler(EXC_SCIF_BRI, NULL, NULL);
    irq_set_handler(EXC_SCIF_RXI, NULL, NULL);
    SCSPTR2 = 0;
    irq_restore(irq_state);
    port_open = 0;
    /* KOS's driver programs the port again with its own speed (it keeps no other state that this touched) */
    scif_init();
    dbgio_enable();
}

int
serial_port_is_open(void) {
    return port_open;
}

int
serial_port_write(const uint8_t* data, size_t len, int timeout_ms) {
    size_t i;

    if (!port_open) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        if (sd_suspended) {
            return -1; /* the SD card has the pins: the frame is lost, PPP and TCP send again */
        }
        if (!(SCFSR2 & 0x20)) {
            uint64_t start = timer_ms_gettime64();
            while (!(SCFSR2 & 0x20)) {
                if (sd_suspended) {
                    return -1;
                }
                if ((int)(timer_ms_gettime64() - start) >= timeout_ms) {
                    stat_tx_blocked++;
                    return -1;
                }
                thd_pass();
            }
        }
        int irq_state = irq_disable();
        if (sd_suspended) {
            irq_restore(irq_state);
            return -1;
        }
        SCFTDR2 = data[i];
        SCFSR2 &= 0xff9f; /* TDFE, TEND */
        irq_restore(irq_state);
    }
    return 0;
}

/* The SD card (KOS's driver drives the same pins by hand, as SPI: scif_spi) and the serial link take turns. A DC-PicoLink
 * cable sends SPI traffic to the card and goes back to serial about 200 ms after it stops; what is sent meanwhile is lost
 * and PPP sends it again. Without these turns an SD access during a PPP session (the Serial VMU copy before a game starts,
 * a settings save) ran with the UART still driving the pins: every SD wait ran to its end (seconds each), and the menu
 * looked hung. */
void
serial_port_sd_enter(void) {
    int irq_state = irq_disable();
    if (port_open && !sd_suspended) {
        sd_suspended = 1;
        drain_fifo();  /* what has arrived so far still counts */
        SCSCR2 = 0;    /* no transmit, receive or interrupts */
    }
    irq_restore(irq_state);
    /* the card's pins as KOS's SD driver set them up at sd_init(); also after KOS's UART driver had the port (scif_init) */
    (void)scif_spi_init();
}

/* The open port, set up again (interrupts are off) */
static void
port_again(void) {
    SCSCR2 = 0;
    SCFCR2 = 0x06; /* FIFOs in reset */
    SCSMR2 = 0;    /* 8N1, P0 clock */
    SCBRR2 = (uint8_t)ss_divider(port_baud);
    SCFCR2 = 0x48; /* out of reset, RTS/CTS (MCE), receive trigger at 4 */
    SCSPTR2 = ring_paused ? 0x20 : 0;
    (void)SCFSR2;
    SCFSR2 = 0x60;
    (void)SCLSR2;
    SCLSR2 = 0;
    SCSCR2 = 0x30 | 0x48; /* TE, RE, receive and receive-error interrupts */
}

void
serial_port_sd_leave(void) {
    int irq_state;

    if (!port_open || !sd_suspended) {
        return;
    }
    irq_state = irq_disable();
    err_from = timer_ms_gettime64() + 5000;
    port_again();
    sd_suspended = 0;
    irq_restore(irq_state);
}

void
serial_port_set_baud(int baud) {
    int irq_state;

    if (!port_open) {
        return;
    }
    for (int i = 0; i < 10 && !(SCFSR2 & 0x40); i++) { /* TEND: the last byte is out */
        thd_sleep(10);
    }
    irq_state = irq_disable();
    port_baud = baud;
    if (!sd_suspended) { /* else serial_port_sd_leave() does it */
        port_again();
    }
    stat_rx = stat_err = 0;
    irq_restore(irq_state);
    thd_sleep(10);
    serial_port_discard();
}

void
serial_port_stats(uint32_t* rx, uint32_t* errors, uint32_t* tx_blocked) {
    *rx = stat_rx;
    *errors = stat_err;
    *tx_blocked = stat_tx_blocked;
}

size_t
serial_port_read(uint8_t* out, size_t max) {
    size_t n = 0;
    int irq_state = irq_disable();

    while (n < max && ring_count > 0) {
        out[n++] = ring[ring_tail];
        ring_tail = (ring_tail + 1) % RING_SIZE;
        ring_count--;
    }
    if (ring_paused && RING_SIZE - ring_count >= 256) {
        ring_paused = 0;
        SCSPTR2 = 0;
    }
    irq_restore(irq_state);
    return n;
}

void
serial_port_discard(void) {
    int irq_state = irq_disable();
    ring_head = ring_tail = ring_count = 0;
    if (ring_paused) {
        ring_paused = 0;
        SCSPTR2 = 0;
    }
    irq_restore(irq_state);
}

int
serial_port_command(const char* cmd, const char* const* replies, int nreplies, int timeout_ms, volatile int* cancel,
                    char* line_out, size_t line_len) {
    char line[64];
    size_t used = 0;
    uint64_t start;

    serial_port_discard();
    if (serial_port_write((const uint8_t*)cmd, strlen(cmd), 500) < 0
        || serial_port_write((const uint8_t*)"\r", 1, 500) < 0) {
        return -1;
    }
    start = timer_ms_gettime64();
    while ((int)(timer_ms_gettime64() - start) < timeout_ms) {
        uint8_t c;
        if (cancel != NULL && *cancel) {
            return -2;
        }
        if (serial_port_read(&c, 1) == 0) {
            thd_sleep(10);
            continue;
        }
        if (c != '\r' && c != '\n') {
            if (used < sizeof(line) - 1) {
                line[used++] = (char)c;
            }
            continue;
        }
        line[used] = '\0';
        for (int i = 0; i < nreplies; i++) {
            if (used > 0 && strncmp(line, replies[i], strlen(replies[i])) == 0) {
                if (line_out != NULL && line_len > 0) {
                    strncpy(line_out, line, line_len - 1);
                    line_out[line_len - 1] = '\0';
                }
                return i;
            }
        }
        used = 0; /* an echo or anything else: keep listening */
    }
    return -1;
}

/* No "AT" after the start and no ~: a DC-PicoLink takes the first for a new command and never echoes the other (it starts PPP). Every bit pattern a line can have next to each other. */
static const char echo_line[] = "AT+UUUUUUUU3333ffff0123456789oooowwww@@@@pppp<<<<xxxxDDDD!!!!zyxwvutsrqponmlk";

int
serial_port_echo_test(volatile int* cancel) {
    static const char ok[] = "\r\nOK\r\n";
    char got[2 * sizeof(echo_line) + 32];
    size_t n = 0;
    uint64_t start;

    serial_port_discard();
    if (serial_port_write((const uint8_t*)echo_line, sizeof(echo_line) - 1, 500) < 0 || serial_port_write((const uint8_t*)"\r", 1, 500) < 0) {
        return 0;
    }
    start = timer_ms_gettime64();
    while ((int)(timer_ms_gettime64() - start) < 500 && n < sizeof(got) - 1) {
        size_t k = serial_port_read((uint8_t*)got + n, sizeof(got) - 1 - n);
        if (cancel != NULL && *cancel) {
            return -2;
        }
        if (k == 0) {
            thd_sleep(10);
            continue;
        }
        n += k;
        got[n] = '\0';
        if (n >= sizeof(ok) - 1 && memcmp(got + n - (sizeof(ok) - 1), ok, sizeof(ok) - 1) == 0) {
            return memcmp(got, echo_line, sizeof(echo_line) - 1) == 0;
        }
    }
    return 0;
}

int
serial_port_stream_test(volatile int* cancel) {
    enum { LINES = 48, SEND = sizeof(echo_line), ANSWER = sizeof(echo_line) + 6 }; /* sent: the line and a CR; back: both, CR LF "OK" CR LF */
    static const char ok[] = "\r\nOK\r\n";
    char send[SEND], want[ANSWER];
    uint8_t got[128];
    const uint32_t errors = stat_err;
    const uint64_t begin = timer_ms_gettime64();

    memcpy(send, echo_line, SEND);
    send[SEND - 1] = '\r';
    memcpy(want, send, SEND);
    memcpy(want + SEND, ok, 6);
    serial_port_discard();
    do {
        int n = 0;
        uint64_t last;
        for (int i = 0; i < LINES; i++) { /* the answers fit into the ring */
            if (cancel != NULL && *cancel) {
                return -2;
            }
            if (serial_port_write((const uint8_t*)send, SEND, 500) < 0) {
                return 0;
            }
        }
        last = timer_ms_gettime64();
        while (n < LINES * ANSWER) {
            const size_t k = serial_port_read(got, sizeof(got));
            if (k == 0) {
                if (timer_ms_gettime64() - last > 500) {
                    return 0;
                }
                thd_sleep(5);
                continue;
            }
            last = timer_ms_gettime64();
            for (size_t i = 0; i < k; i++, n++) {
                if (got[i] != (uint8_t)want[n % ANSWER]) {
                    return 0;
                }
            }
        }
        if (stat_err != errors) {
            return 0;
        }
    } while (timer_ms_gettime64() - begin < 250);
    return 1;
}
