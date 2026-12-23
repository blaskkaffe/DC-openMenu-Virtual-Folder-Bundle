/* bgm: see bgm.h. */
#include <malloc.h>
#include <stdint.h>
#include <string.h>

#include <arch/timer.h>
#include <dc/sound/sound.h>
#include <dc/sound/stream.h>
#include <dc/spu.h>
#include <kos/fs.h>
#include <kos/thread.h>

#include <openmenu_settings.h>

#include "../sound.h"
#include "aica_pair.h"
#include "bgm.h"
#include "radio.h"

#define BGM_FILE "/cd/BGM.ADP"
#define HEADER_LEN 32

#define FILE_RING (256 << 10) /* 6 seconds of stereo at 44.1 kHz: loading art may keep the drive that long */
#define FILE_CHUNK (16 << 10)

#define CH_BYTES (32 << 10) /* sound RAM of one channel: 65536 samples, the most a channel can address */
#define CH_SAMPLES (CH_BYTES * 2)
#define CH_BLOCK (2 << 10) /* written at a time: 4096 samples */
#define SPU_BASE (AICA_RAM_END - 2 * CH_BYTES)

static file_t fd = FILEHND_INVALID;
static uint32_t rate;
static int stereo, found;
static aica_pair pair;

static kthread_t* thd;
static volatile int stop;

static uint8_t* ring;
static uint32_t ring_in, ring_out, ring_level;

int
bgm_available(void) {
    return found;
}

void
bgm_init(void) {
    uint8_t h[HEADER_LEN];
    if (sound_ram_end() == 0 || sound_ram_end() > SPU_BASE) {
        return; /* no sound driver, or its banks are where the music would go */
    }
    fd = fs_open(BGM_FILE, O_RDONLY);
    if (fd == FILEHND_INVALID) {
        return;
    }
    uint32_t words[3];
    int ok = fs_read(fd, h, sizeof(h)) == (ssize_t)sizeof(h) && !memcmp(h, "OMBG", 4) && fs_total(fd) > HEADER_LEN;
    memcpy(words, h + 4, sizeof(words)); /* version, sample rate, channels (16 bits) */
    rate = words[1];
    int channels = (int)(words[2] & 0xFFFF);
    stereo = channels == 2;
    if (!ok || words[0] != 1 || rate < 8000 || rate > 44100 || channels < 1 || channels > 2) {
        fs_close(fd);
        fd = FILEHND_INVALID;
        return;
    }
    found = 1;
}

/* ---- The file ---- */

static void
ring_fill(void) {
    if (FILE_RING - ring_level < FILE_CHUNK) {
        return;
    }
    uint32_t run = FILE_RING - ring_in < FILE_CHUNK ? FILE_RING - ring_in : FILE_CHUNK; /* the rest goes to the start of the ring next time */
    ssize_t got = fs_read(fd, ring + ring_in, run);
    if (got == 0) {
        fs_seek(fd, HEADER_LEN, SEEK_SET); /* the end: from the top again, without a gap */
    } else if (got > 0) {
        ring_in = (ring_in + (uint32_t)got) % FILE_RING;
        ring_level += (uint32_t)got;
    }
}

/* The next block of the ring into both channels at `offset` of their sound RAM; silence when the disc has not kept up. */
static void
feed(uint32_t offset) {
    static uint32_t in[CH_BLOCK / 2] __attribute__((aligned(32)));
    static uint32_t part[2][CH_BLOCK / 4] __attribute__((aligned(32)));
    uint32_t want = stereo ? 2 * CH_BLOCK : CH_BLOCK;
    if (ring_level >= want) {
        memcpy(in, ring + ring_out, want);
        ring_out = (ring_out + want) % FILE_RING;
        ring_level -= want;
    } else {
        memset(in, 0, want);
    }
    if (stereo) {
        snd_adpcm_split(in, part[0], part[1], want);
        spu_memload(SPU_BASE + offset, part[0], CH_BLOCK);
        spu_memload(SPU_BASE + CH_BYTES + offset, part[1], CH_BLOCK);
    } else {
        spu_memload(SPU_BASE + offset, in, CH_BLOCK);
    }
}

static void*
bgm_main(void* param) {
    (void)param;
    ring_in = ring_out = ring_level = 0;
    fs_seek(fd, HEADER_LEN, SEEK_SET);
    for (int i = 0; i < 6 && !stop; i++) {
        ring_fill();
    }
    uint32_t written = 0; /* samples given to the chip since the start */
    for (uint32_t o = 0; o < CH_BYTES; o += CH_BLOCK, written += CH_BLOCK * 2) {
        feed(o);
    }
    pair = (aica_pair){AICA_ADPCM, SPU_BASE, CH_BYTES, CH_SAMPLES, rate, stereo};
    aica_pair_attenuate(0);
    aica_pair_start(&pair);
    uint64_t t0 = timer_us_gettime64();
    int64_t drift = 0; /* samples: what the chip is ahead of the clock */
    while (!stop) {
        ring_fill();
        int64_t played = (int64_t)((timer_us_gettime64() - t0) * rate / 1000000u) + drift;
        uint32_t clock_pos = (uint32_t)played & (CH_SAMPLES - 1);
        int32_t off = (int32_t)((aica_pair_position(&pair, clock_pos) - clock_pos) & (CH_SAMPLES - 1));
        off = off >= CH_SAMPLES / 2 ? off - CH_SAMPLES : off;
        drift += off;
        played += off;
        /* write up to one block behind the point being played; after a long stall go on right where it plays */
        if (played > (int64_t)written) {
            written = (uint32_t)((played + CH_BLOCK * 4) & ~(int64_t)(CH_BLOCK * 2 - 1));
        }
        while (!stop && (int64_t)written + CH_BLOCK * 2 + 64 <= played + CH_SAMPLES) {
            feed((written & (CH_SAMPLES - 1)) / 2);
            written += CH_BLOCK * 2;
        }
        thd_sleep(FILE_RING - ring_level >= FILE_CHUNK ? 10 : 40);
    }
    aica_pair_stop();
    return NULL;
}

static void
bgm_stop(void) {
    if (thd) {
        stop = 1;
        thd_join(thd, NULL);
        thd = NULL;
        free(ring);
        ring = NULL;
    }
}

void
bgm_tick(void) {
    int want = found && sf_music[0] == MUSIC_ON && !radio_has_sound(); /* the radio plays on the same two channels */
    if (want && !thd) {
        ring = memalign(32, FILE_RING);
        stop = 0;
        thd = ring ? thd_create(0, bgm_main, NULL) : NULL;
        if (!thd) { /* no memory for it: not asked again */
            free(ring);
            ring = NULL;
            found = 0;
            return;
        }
        thd_set_prio(thd, PRIO_DEFAULT + 2); /* below the menu, above the workers */
    } else if (!want && thd) {
        bgm_stop();
    }
}

void
bgm_shutdown(void) {
    bgm_stop();
    if (fd != FILEHND_INVALID) {
        fs_close(fd);
        fd = FILEHND_INVALID;
    }
    found = 0;
}
