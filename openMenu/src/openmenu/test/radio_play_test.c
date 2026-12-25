/*
 * radio_play_test: runs the web radio's player (backend/radio.c, its two threads, real sockets) on a PC against test/radio_server.py. The
 * sound chip is played by this file: it reads the "sound RAM" at its own speed (0.2 % faster than the clock, as chips differ) and keeps
 * what would be heard. Built and run by test/radio_play_test.sh, which compares that with the MP3 file.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <arch/timer.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <kos/fs.h>
#include <kos/thread.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#include "aica_pair.h"
#include "heard.h"
#include "radio.h"

/* ---- the chip ---- */
#define CHIP 1.002
static uint8_t ram[AICA_RAM_END];
static aica_pair now;
static volatile int on;
static uint64_t t_on;
static pthread_mutex_t chip = PTHREAD_MUTEX_INITIALIZER;
static FILE* heard;
static int64_t heard_n;

void
spu_memload(uintptr_t to, const void* from, size_t n) {
    assert(to + n <= AICA_RAM_END && to >= AICA_RAM_END - 131072 && !(to & 3) && !((uintptr_t)from & 3) && !(n & 3));
    memcpy(ram + to, from, n);
}

static int64_t
chip_at(void) {
    return (int64_t)((double)(timer_us_gettime64() - t_on) * now.rate * CHIP / 1e6);
}

static void*
speaker(void* a) {
    for (;; usleep(3000)) {
        pthread_mutex_lock(&chip);
        for (int64_t to = on ? chip_at() : 0; on && heard_n < to; heard_n++) {
            const uint32_t i = (uint32_t)(heard_n & (now.samples - 1)) * 2;
            fwrite(ram + now.base + i, 2, 1, heard);
            fwrite(ram + now.base + (now.stereo ? now.ch_bytes : 0) + i, 2, 1, heard);
        }
        pthread_mutex_unlock(&chip);
    }
    return a;
}

void
aica_pair_start(const aica_pair* p) {
    pthread_mutex_lock(&chip);
    now = *p, on = 1, heard_n = 0, t_on = timer_us_gettime64();
    pthread_mutex_unlock(&chip);
    fprintf(stderr, "sound on: %u Hz, %d\n", p->rate, p->stereo + 1);
}

void
aica_pair_stop(void) {
    pthread_mutex_lock(&chip);
    on = 0;
    pthread_mutex_unlock(&chip);
    fprintf(stderr, "sound off after %lld\n", (long long)heard_n);
}

uint32_t
aica_pair_position(const aica_pair* p, uint32_t clock_pos) {
    const uint32_t pos = (uint32_t)chip_at() & (p->samples - 1);
    int32_t off = (int32_t)((pos - clock_pos) & (p->samples - 1));
    off = off >= (int32_t)p->samples / 2 ? off - (int32_t)p->samples : off;
    return off > -2048 && off < 2048 ? pos : clock_pos;
}

void aica_pair_attenuate(int level) { (void)level; }
uint32_t sound_ram_end(void) { return 0x100000; }

/* ---- the network ---- */
int
dc99_net_wait(int fd, short events, uint64_t deadline, volatile int* stop) {
    while (timer_ms_gettime64() < deadline) {
        struct pollfd p = {fd, events, 0};
        if (*stop) return -1;
        if (poll(&p, 1, 100) > 0) return p.revents;
    }
    return 0;
}

int
dc99_net_open(const char* host, int port, volatile int* stop) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    (void)stop;
    if (inet_pton(AF_INET, host, &a.sin_addr) != 1) return -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(fd, (struct sockaddr*)&a, sizeof(a))) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

/* heard_now() gives what the chip is playing: how far off (samples), or -1 when it is something else */
static int
heard_off(void) {
    int16_t pcm[1024];
    const int64_t at = chip_at();
    if (!heard_now(pcm, 1024) || !on) return 0;
    for (int d = 0; d < 1200; d++) {
        for (int s = -1; s < 2; s += 2) {
            int i = 0;
            for (; i < 1024; i++) {
                const uint32_t k = (uint32_t)(at + s * d + i) & (now.samples - 1);
                int16_t l, r;
                memcpy(&l, ram + now.base + k * 2, 2), memcpy(&r, ram + now.base + (now.stereo ? now.ch_bytes : 0) + k * 2, 2);
                if (pcm[i] != (int16_t)((l + r) >> 1)) break;
            }
            if (i == 1024) return d;
        }
    }
    return -1;
}

/* the disc, and with /sd in front the serial SD card */
file_t fs_open(const char* path, int mode) { return open(strncmp(path, "/sd/", 4) ? path : path + 3, mode); }
off_t fs_seek(file_t f, off_t at, int whence) { return lseek(f, at, whence); }
ssize_t fs_read(file_t f, void* buf, size_t n) { assert(!((uintptr_t)buf & 31)); usleep(3000); return read(f, buf, n); }
int fs_close(file_t f) { return close(f); }

int
main(int argc, char** argv) { /* <url> <seconds> <file> */
    static const char* const names[] = {"off", "waiting", "connecting", "buffering", "playing", "failed", "ended"};
    pthread_t t;
    assert(argc > 3);
    heard = fopen(argv[3], "wb");
    pthread_create(&t, NULL, speaker, NULL);
    rl_station s = {"Test", ""};
    snprintf(s.url, sizeof(s.url), "%s", argv[1]);
    radio_play(&s);
    char last[400] = "";
    int worst = 0, lost = 0;
    for (int f = 0; f < atoi(argv[2]) * 60; f++) {
        radio_status_t st;
        char line[400];
        radio_tick(f > 20 && argv[1][0] != '/'); /* a song does not wait for the network */
        radio_status(&st);
        snprintf(line, sizeof(line), "%s | %s | %s | %d kbps %d Hz", names[st.state], st.title, st.state == RADIO_FAILED ? st.note : "", st.kbps, st.hz);
        if (strcmp(line, last)) printf("%5.1f s (%d s played) %s\n", f / 60.0, st.seconds, strcpy(last, line));
        const int off = heard_off();
        worst = off > worst ? off : worst, lost += off < 0;
        usleep(16667);
        if (argc > 4 && f % 40 == 39) radio_play(&s); /* zapping */
    }
    printf("heard_now: at most %d samples off, %d times something else\n", worst, lost);
    assert(argc > 4 || lost <= 2); /* the sound may stop between the two looks */
    const uint64_t t0 = timer_ms_gettime64();
    radio_shutdown();
    assert(!radio_has_sound() && !on);
    printf("shut down in %d ms\n", (int)(timer_ms_gettime64() - t0));
    fclose(heard);
    return 0;
}
