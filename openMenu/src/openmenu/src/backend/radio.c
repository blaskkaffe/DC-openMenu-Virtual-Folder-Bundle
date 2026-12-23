/* radio: see radio.h. */
#include <malloc.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <arch/timer.h>
#include <dc/spu.h>
#include <kos/mutex.h>
#include <kos/thread.h>

#include "../sound.h"
#include "aica_pair.h"
#include "radio.h"
#include "radio_proto.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"

/* dc99_chat.c: sockets that notice a stop flag */
int dc99_net_open(const char* host, int port, volatile int* stop);
int dc99_net_wait(int fd, short events, uint64_t deadline, volatile int* stop);

#define RING (128 << 10) /* received and not decoded yet: 8 seconds at 128 kbit/s */
#define PREBUFFER_MS 2500
#define SILENT_MS 10000  /* nothing received for this long: connect again */
#define RETRIES 4        /* in a row, without a second of music between them */
#define IN_BYTES 8192    /* what the decoder looks at */
#define LEAD_MIN 4096    /* samples: with less than this ahead and nothing to decode the sound stops before it repeats */

static mutex_t lock = MUTEX_INITIALIZER; /* status, and the request */
static radio_status_t st;
static rl_station want;
static int waiting;               /* a station is chosen, the console is not online yet */
static volatile unsigned gen;     /* counts the requests; 0 in `active` = none */
static volatile int active;       /* a station is to be played */
static volatile int net_abort;    /* the receiving thread: drop what you do */
static volatile int quit;
static kthread_t *net_thd, *play_thd;
static int volume = 80;

static uint8_t* ring;
static volatile uint32_t ring_in, ring_out; /* bytes since the station was connected */
static volatile unsigned ring_gen;          /* the request whose stream is in the ring, 0 = none */
static volatile unsigned play_gen;          /* the request the decoding thread is at */
static volatile int stream_kbps;

/* The last samples put into sound RAM, in mono, and where in them the chip is: for radio_heard(). */
#define HEARD 32768 /* samples, as many as the sound RAM ring holds at most */
static int16_t* heard;
static struct {
    uint64_t t0; /* 0: no sound */
    int64_t drift, written;
    uint32_t rate;
} at_now;

/* ---- status ---- */

static void
set_state(unsigned g, int state, const char* note) {
    mutex_lock(&lock);
    if (g == gen && active) {
        st.state = state;
        if (note) {
            snprintf(st.note, sizeof(st.note), "%s", note);
        }
    }
    mutex_unlock(&lock);
}

void
radio_status(radio_status_t* out) {
    mutex_lock(&lock);
    *out = st;
    mutex_unlock(&lock);
}

/* ---- receiving ---- */

static int
send_all(int fd, const char* p, size_t n) {
    const uint64_t deadline = timer_ms_gettime64() + 10000;
    while (n) {
        ssize_t k = send(fd, p, n, 0);
        if (k > 0) {
            p += k, n -= (size_t)k;
        } else if (dc99_net_wait(fd, POLLWRNORM, deadline, &net_abort) <= 0) {
            return -1;
        }
    }
    return 0;
}

/* Up to `n` bytes; 0 at the end of the stream, -1 when nothing came in time, -2 when asked to stop. */
static int
receive(int fd, void* buf, int n) {
    const uint64_t deadline = timer_ms_gettime64() + SILENT_MS;
    for (;;) {
        ssize_t k = recv(fd, buf, (size_t)n, 0);
        if (k > 0) {
            return (int)k;
        }
        if (k == 0) {
            return 0;
        }
        int r = dc99_net_wait(fd, POLLRDNORM, deadline, &net_abort);
        if (r < 0) {
            return -2;
        }
        if (r == 0) {
            return -1;
        }
        if ((r & (POLLHUP | POLLERR)) && !(r & POLLRDNORM)) {
            return 0;
        }
    }
}

/* Connects to `url`, follows redirects and playlists. Returns the socket with the header read (what came after it is in `buf`, *have
 * bytes), or -1 with the reason in *why (NULL: asked to stop). *again: worth another try. */
static int
open_stream(char* url, size_t url_size, rp_answer* a, char* buf, int size, int* have, const char** why, int* again) {
    *again = 1;
    for (int hop = 0; hop < 6; hop++) {
        char host[128], req[512];
        const char* path;
        int port;
        *why = "The station's address is not valid";
        if (rp_split(url, host, sizeof(host), &port, &path) != 0) {
            *again = 0;
            return -1;
        }
        int fd = dc99_net_open(host, port, &net_abort);
        if (fd < 0) {
            *why = fd == -2 ? NULL : "The station does not answer";
            return -1;
        }
        const int n = rp_request(req, sizeof(req), host, port, path);
        *why = "The station does not answer";
        int len = 0, head = 0;
        if (n && send_all(fd, req, (size_t)n) == 0) {
            while (!(head = rp_parse(buf, (size_t)len, a)) && len < size) {
                const int k = receive(fd, buf + len, size - len);
                if (k == -2) {
                    *why = NULL;
                }
                if (k <= 0) {
                    break;
                }
                len += k;
            }
        }
        if (head <= 0) {
            close(fd);
            return -1;
        }
        *have = len - head;
        memmove(buf, buf + head, (size_t)*have);
        char next[RL_URL];
        if (a->code >= 300 && a->code < 400 && a->location[0]) {
            close(fd);
            if (rp_redirect(url, a->location, next, sizeof(next)) != 0) {
                *why = "Needs HTTPS: not possible here";
                *again = 0;
                return -1;
            }
        } else if (a->code != 200) {
            close(fd);
            *why = a->code == 404 || a->code == 410 ? "This station is gone" : "The station said no";
            *again = a->code >= 500;
            return -1;
        } else if (a->kind == RP_PLAYLIST) {
            while (*have < size) {
                const int k = receive(fd, buf + *have, size - *have);
                if (k <= 0) {
                    break;
                }
                *have += k;
            }
            close(fd);
            if (rp_playlist(buf, (size_t)*have, next, sizeof(next)) != 0) {
                *why = "Needs HTTPS: not possible here";
                *again = 0;
                return -1;
            }
        } else if (a->kind != RP_MP3) {
            close(fd);
            *why = a->kind == RP_AAC || a->kind == RP_HLS ? "This station is AAC: only MP3 plays here"
                 : a->kind == RP_OGG ? "This station is Ogg: only MP3 plays here" : "There is no radio at this address";
            *again = 0;
            return -1;
        } else {
            return fd;
        }
        snprintf(url, url_size, "%s", next);
    }
    *why = "The station's address leads nowhere";
    *again = 0;
    return -1;
}

static void
ring_put(const uint8_t* p, int n) {
    while (n > 0 && !net_abort) {
        const uint32_t room = RING - (ring_in - ring_out);
        if (!room) {
            thd_sleep(20); /* the server waits with us */
            continue;
        }
        const uint32_t at = ring_in & (RING - 1);
        uint32_t k = (uint32_t)n < room ? (uint32_t)n : room;
        k = k < RING - at ? k : RING - at;
        memcpy(ring + at, p, k);
        ring_in += k; /* after the bytes are there */
        p += k, n -= (int)k;
    }
}

static void
serve(unsigned g, const rl_station* s, char* buf, int size) {
    char url[RL_URL];
    int tries = 0;
    while (!net_abort && !quit) {
        rp_answer a;
        const char* why;
        int have = 0, again;
        snprintf(url, sizeof(url), "%s", s->url); /* from the start again: a redirect may lead somewhere else now */
        if (ring_gen != g) { /* else it is connected again while the buffer still plays */
            set_state(g, RADIO_CONNECTING, NULL);
        }
        int fd = open_stream(url, sizeof(url), &a, buf, size, &have, &why, &again);
        const uint64_t t0 = timer_ms_gettime64();
        if (fd >= 0) {
            const int fresh = ring_gen != g;
            if (fresh) { /* a fresh ring, once the decoder has let go of the old one */
                while (play_gen != 0 && !net_abort) {
                    thd_sleep(10);
                }
                ring_in = ring_out = 0;
            }
            stream_kbps = a.kbps;
            mutex_lock(&lock);
            if (g == gen) {
                st.kbps = a.kbps;
                if (!st.station[0]) {
                    snprintf(st.station, sizeof(st.station), "%.47s", a.name);
                }
            }
            mutex_unlock(&lock);
            if (fresh) {
                set_state(g, RADIO_BUFFERING, NULL);
            }
            ring_gen = g;
            rp_body body;
            rp_body_init(&body, &a);
            int titles = 0;
            int n = have;
            for (;;) {
                n = rp_body_feed(&body, (uint8_t*)buf, n);
                if (body.title_gen != titles) {
                    titles = body.title_gen;
                    mutex_lock(&lock);
                    if (g == gen) {
                        snprintf(st.title, sizeof(st.title), "%s", body.title);
                    }
                    mutex_unlock(&lock);
                }
                ring_put((uint8_t*)buf, n);
                if (body.ended || net_abort || (n = receive(fd, buf, 4096)) <= 0) {
                    break;
                }
            }
            close(fd);
            why = "The station stopped sending";
            again = 1;
        }
        if (net_abort || quit || !why) {
            return;
        }
        tries = timer_ms_gettime64() - t0 > 15000 ? 1 : tries + 1; /* it played for a while: a new row of tries */
        if (!again || tries >= RETRIES) {
            while (ring_gen == g && ring_in != ring_out && !net_abort) {
                thd_sleep(50); /* play what is here */
            }
            ring_gen = 0;
            set_state(g, RADIO_FAILED, why);
            return;
        }
        for (int i = 0; i < 10 * tries && !net_abort; i++) {
            thd_sleep(100);
        }
    }
}

static void*
net_main(void* arg) {
    (void)arg;
    enum { BUF = 8192 };
    char* buf = malloc(BUF);
    unsigned done = 0;
    while (!quit) {
        rl_station s;
        net_abort = 0; /* before the request is read: one that comes after this sets it again */
        mutex_lock(&lock);
        const unsigned g = gen;
        const int go = active && g != done;
        s = want;
        mutex_unlock(&lock);
        if (!go || !buf) {
            thd_sleep(50);
            continue;
        }
        done = g;
        serve(g, &s, buf, BUF);
        if (ring_gen == g) {
            ring_gen = 0;
        }
    }
    free(buf);
    return NULL;
}

/* ---- decoding ---- */

typedef struct {
    mp3dec_t dec;
    uint8_t in[IN_BYTES];
    int in_n, in_at;
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME] __attribute__((aligned(32)));
    int16_t side[2][MINIMP3_MAX_SAMPLES_PER_FRAME / 2] __attribute__((aligned(32)));
    int samples, hz, channels, kbps; /* of the frame in pcm */
} player;

/* The next frame of music into p->pcm: 1, or 0 when the ring does not hold a whole one yet. */
static int
decode(player* p) {
    for (;;) {
        if (p->in_n - p->in_at < 4096) { /* a frame has at most 1441 bytes, and the next one's start is looked at */
            memmove(p->in, p->in + p->in_at, (size_t)(p->in_n - p->in_at));
            p->in_n -= p->in_at;
            p->in_at = 0;
            uint32_t k = ring_in - ring_out;
            if (k > (uint32_t)(IN_BYTES - p->in_n)) {
                k = (uint32_t)(IN_BYTES - p->in_n);
            }
            for (uint32_t left = k; left;) {
                const uint32_t at = ring_out & (RING - 1), run = left < RING - at ? left : RING - at;
                memcpy(p->in + p->in_n, ring + at, run);
                p->in_n += (int)run;
                ring_out += run;
                left -= run;
            }
        }
        if (p->in_n - p->in_at < 2048) {
            return 0;
        }
        mp3dec_frame_info_t info;
        const int n = mp3dec_decode_frame(&p->dec, p->in + p->in_at, p->in_n - p->in_at, p->pcm, &info);
        p->in_at += info.frame_bytes;
        if (n > 0 && info.hz >= 8000) {
            p->samples = n;
            p->hz = info.hz;
            p->channels = info.channels;
            p->kbps = info.bitrate_kbps;
            return 1;
        }
        if (!info.frame_bytes) {
            p->in_at = p->in_n; /* nothing in it looks like music */
        }
    }
}

/* Where the chip is, for radio_heard(). */
static void
note_position(uint64_t t0, int64_t drift, int64_t written, uint32_t rate) {
    mutex_lock(&lock);
    at_now.t0 = t0, at_now.drift = drift, at_now.written = written, at_now.rate = rate;
    mutex_unlock(&lock);
}

int
radio_heard(int16_t* out, int n) {
    mutex_lock(&lock);
    const uint64_t t0 = at_now.t0;
    const int64_t drift = at_now.drift, written = at_now.written;
    const uint32_t rate = at_now.rate;
    mutex_unlock(&lock);
    /* from here on, not up to here: the picture is seen a frame or two later, and what was heard may be overwritten already */
    const int64_t played = t0 ? (int64_t)((timer_us_gettime64() - t0) * rate / 1000000u) + drift : 0;
    if (!t0 || !heard || played < 0 || played + n > written) {
        memset(out, 0, (size_t)n * sizeof(*out));
        return 0;
    }
    const uint32_t at = (uint32_t)played & (HEARD - 1), first = HEARD - at < (uint32_t)n ? HEARD - at : (uint32_t)n;
    memcpy(out, heard + at, first * sizeof(*out));
    memcpy(out + first, heard, ((uint32_t)n - first) * sizeof(*out));
    return (int)rate;
}

/* The frame in p->pcm into the ring in sound RAM, at sample `at`. */
static void
store(player* p, const aica_pair* a, uint32_t at) {
    const int n = p->samples;
    const int sides = a->stereo ? 2 : 1;
    if (a->stereo) {
        const int16_t* s = p->pcm;
        int16_t *l = p->side[0], *r = p->side[1];
        for (int i = 0; i < n; i++) {
            const int a_l = *s++, a_r = *s++;
            *l++ = (int16_t)a_l;
            *r++ = (int16_t)a_r;
            heard[(at + (uint32_t)i) & (HEARD - 1)] = (int16_t)((a_l + a_r) >> 1);
        }
    } else {
        for (int i = 0; i < n; i++) {
            heard[(at + (uint32_t)i) & (HEARD - 1)] = p->pcm[i];
        }
    }
    at &= a->samples - 1;
    const uint32_t first = a->samples - at < (uint32_t)n ? a->samples - at : (uint32_t)n;
    for (int c = 0; c < sides; c++) {
        int16_t* src = a->stereo ? p->side[c] : p->pcm;
        const uint32_t base = a->base + (uint32_t)c * a->ch_bytes;
        spu_memload(base + at * 2, src, first * 2);
        if (first < (uint32_t)n) {
            spu_memload(base, src + first, ((uint32_t)n - first) * 2);
        }
    }
}

/* Plays the stream in the ring until it is another one's turn. */
static void
play_stream(player* p, unsigned g) {
    aica_pair a = {AICA_PCM16, 0, 0, 0, 0, 0};
    a.ch_bytes = sound_ram_end() && sound_ram_end() <= AICA_RAM_END - (128u << 10) ? 64u << 10 : 32u << 10;
    a.base = AICA_RAM_END - 2 * a.ch_bytes;
    a.samples = a.ch_bytes / 2;
    if (!sound_ram_end() || sound_ram_end() > a.base) {
        set_state(g, RADIO_FAILED, "No room in the sound chip");
        net_abort = 1;
        return;
    }
    mp3dec_init(&p->dec);
    p->in_n = p->in_at = 0;
    int held = 0; /* a decoded frame waits in p->pcm */
    double total = 0; /* seconds played before the sound started last */
    while (ring_gen == g && !quit) {
        /* fill up first */
        int kbps = stream_kbps ? stream_kbps : 128;
        uint32_t need = (uint32_t)(kbps * PREBUFFER_MS / 8);
        need = need < 16384 ? 16384 : need > RING * 3 / 4 ? RING * 3 / 4 : need;
        const uint32_t have = ring_in - ring_out;
        if (have < need) {
            mutex_lock(&lock);
            if (gen == g && active && st.state != RADIO_FAILED) {
                st.state = RADIO_BUFFERING;
                st.buffered = (int)(have * 100u / need);
            }
            mutex_unlock(&lock);
            thd_sleep(50);
            continue;
        }
        if (!held && !decode(p)) {
            continue; /* no music in what came: more */
        }
        held = 1;
        a.rate = (uint32_t)p->hz;
        a.stereo = p->channels == 2;
        stream_kbps = p->kbps;
        mutex_lock(&lock);
        if (gen == g) {
            st.kbps = p->kbps;
            st.hz = p->hz;
            st.channels = p->channels;
        }
        mutex_unlock(&lock);

        int64_t written = 0;
        while (held && written + p->samples + 512 <= a.samples && ring_gen == g) {
            store(p, &a, (uint32_t)written);
            written += p->samples;
            held = decode(p);
        }
        aica_pair_start(&a);
        set_state(g, RADIO_PLAYING, NULL);
        const uint64_t t0 = timer_us_gettime64();
        int64_t drift = 0, played = 0; /* samples: what the chip is ahead of the clock; played since t0 */
        int same = 1;
        while (ring_gen == g && !quit && same) {
            played = (int64_t)((timer_us_gettime64() - t0) * a.rate / 1000000u) + drift;
            const uint32_t clock_pos = (uint32_t)played & (a.samples - 1);
            int32_t off = (int32_t)((aica_pair_position(&a, clock_pos) - clock_pos) & (a.samples - 1));
            off = off >= (int32_t)a.samples / 2 ? off - (int32_t)a.samples : off;
            drift += off;
            played += off;
            note_position(t0, drift, written, a.rate);
            if (!held) {
                held = decode(p);
            }
            if (held && ((uint32_t)p->hz != a.rate || (p->channels == 2) != a.stereo)) {
                same = 0; /* the station changed its format: start anew with it, once what is there has been heard */
                while (played < written && ring_gen == g && !quit) {
                    thd_sleep(10);
                    played = (int64_t)((timer_us_gettime64() - t0) * a.rate / 1000000u) + drift;
                }
                break;
            }
            if (held && written + p->samples + 512 <= played + a.samples) {
                store(p, &a, (uint32_t)written);
                written += p->samples;
                held = 0;
                continue; /* the next one at once: the ring is filled up before the thread sleeps */
            }
            if (written - played < LEAD_MIN && !held) {
                break; /* the network has not kept up: silence, and fill the buffer again */
            }
            mutex_lock(&lock);
            if (gen == g) {
                st.seconds = (int)(total + (double)played / a.rate);
            }
            mutex_unlock(&lock);
            thd_sleep(20);
        }
        note_position(0, 0, 0, 0);
        aica_pair_stop();
        total += (double)played / a.rate;
    }
}

static void*
play_main(void* arg) {
    player* p = arg;
    while (!quit) {
        const unsigned g = ring_gen;
        if (g) {
            play_gen = g;
            play_stream(p, g);
            while (ring_gen == g && !quit) {
                thd_sleep(20);
            }
            play_gen = 0;
        }
        thd_sleep(20);
    }
    free(p);
    return NULL;
}

/* ---- the menu's side ---- */

static int
start_threads(void) {
    if (net_thd) {
        return 1;
    }
    player* p = memalign(32, sizeof(player));
    ring = ring ? ring : memalign(32, RING);
    heard = heard ? heard : memalign(32, HEARD * sizeof(*heard));
    if (!p || !ring || !heard) {
        free(p);
        return 0;
    }
    quit = 0;
    const kthread_attr_t play_attr = {.stack_size = 65536, .prio = PRIO_DEFAULT + 2, .label = "radio play"}; /* minimp3 works on 16 KB of stack */
    const kthread_attr_t net_attr = {.stack_size = 32768, .prio = PRIO_DEFAULT + 3, .label = "radio net"};
    play_thd = thd_create_ex(&play_attr, play_main, p);
    if (!play_thd) {
        free(p);
        return 0;
    }
    net_thd = thd_create_ex(&net_attr, net_main, NULL);
    if (!net_thd) {
        quit = 1;
        thd_join(play_thd, NULL); /* frees p */
        play_thd = NULL;
        return 0;
    }
    return 1;
}

void
radio_play(const rl_station* s) {
    mutex_lock(&lock);
    memset(&st, 0, sizeof(st));
    want = *s;
    snprintf(st.station, sizeof(st.station), "%s", s->name);
    st.state = RADIO_WAITING;
    active = 0; /* radio_tick() starts it */
    waiting = 1;
    gen++;
    ring_gen = 0;
    net_abort = 1;
    mutex_unlock(&lock);
}

void
radio_stop(void) {
    mutex_lock(&lock);
    waiting = active = 0;
    gen++;
    ring_gen = 0;
    net_abort = 1;
    st.state = RADIO_OFF;
    st.title[0] = '\0';
    mutex_unlock(&lock);
}

void
radio_tick(int online) {
    if (waiting && online) {
        waiting = 0;
        if (!start_threads()) {
            mutex_lock(&lock);
            st.state = RADIO_FAILED;
            snprintf(st.note, sizeof(st.note), "Not enough memory");
            mutex_unlock(&lock);
            return;
        }
        radio_set_volume(volume);
        mutex_lock(&lock);
        st.state = RADIO_CONNECTING;
        active = 1;
        mutex_unlock(&lock);
    }
}

void
radio_set_volume(int percent) {
    volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    /* the chip's steps are 0.4 dB: 48 dB from the loudest to the quietest that is heard, then silence */
    aica_pair_attenuate(volume ? (100 - volume) * 120 / 100 : 255);
}

int
radio_volume(void) {
    return volume;
}

int
radio_has_sound(void) {
    return active || waiting || play_gen != 0;
}

void
radio_shutdown(void) {
    radio_stop();
    if (net_thd) {
        quit = 1;
        net_abort = 1;
        thd_join(net_thd, NULL);
        thd_join(play_thd, NULL);
        net_thd = play_thd = NULL;
    }
    free(ring);
    ring = NULL;
}
