/* bgm: see bgm.h. */
#include <malloc.h>
#include <stdint.h>
#include <string.h>

#include <arch/timer.h>
#include <dc/g2bus.h>
#include <dc/sound/sound.h>
#include <dc/sound/stream.h>
#include <dc/spu.h>
#include <kos/fs.h>
#include <kos/thread.h>

#include <openmenu_settings.h>

#include "../sound.h"
#include "bgm.h"

#define BGM_FILE "/cd/BGM.ADP"
#define HEADER_LEN 32

#define FILE_RING (256 << 10) /* 6 seconds of stereo at 44.1 kHz: loading art may keep the drive that long */
#define FILE_CHUNK (16 << 10)

#define CH_LEFT 62
#define CH_RIGHT 63
#define CH_BYTES (32 << 10) /* sound RAM of one channel: 65536 samples, the most a channel can address */
#define CH_SAMPLES (CH_BYTES * 2)
#define CH_BLOCK (2 << 10) /* written at a time: 4096 samples */
#define SPU_BASE (0x200000 - 2 * CH_BYTES)

#define AICA(x) (0xA0700000u + (x))
#define CH_REG(ch, r) AICA((ch) * 0x80 + (r))
#define REG_MONITOR AICA(0x280C) /* bits 8..13: the channel whose position 0x2814 shows */
#define REG_POSITION AICA(0x2814)
#define KEY_EXECUTE 0x8000u
#define KEY_ON 0x4000u
#define LOOP 0x0200u
#define ADPCM_STREAM (3u << 7)

static file_t fd = FILEHND_INVALID;
static uint32_t rate;
static int stereo, found;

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

/* ---- The two channels ---- */

static void
key_off(void) {
    g2_fifo_wait();
    g2_write_32(CH_REG(CH_LEFT, 0), 0);
    g2_write_32(CH_REG(CH_RIGHT, 0), KEY_EXECUTE); /* "execute" acts on every channel: both stop */
}

static void
channel_setup(int ch, uint32_t addr, uint32_t pan) {
    uint32_t base = 5644800, freq;
    int octave = 7;
    while (rate < base && octave > -8) { /* rate = 44100 * 2^octave * (1 + fraction / 1024) */
        base >>= 1;
        octave--;
    }
    freq = ((uint32_t)(octave & 15) << 11) | (((rate << 10) / base) & 1023);
    g2_fifo_wait();
    g2_write_32(CH_REG(ch, 0x04), addr & 0xFFFF);
    g2_write_32(CH_REG(ch, 0x08), 0);
    g2_write_32(CH_REG(ch, 0x0C), CH_SAMPLES - 1);
    g2_write_32(CH_REG(ch, 0x10), 0x1F); /* no volume envelope */
    g2_write_32(CH_REG(ch, 0x14), 0x1F); /* and off at once */
    g2_write_32(CH_REG(ch, 0x18), freq);
    g2_fifo_wait();
    g2_write_32(CH_REG(ch, 0x1C), 0);
    g2_write_32(CH_REG(ch, 0x20), 0);
    g2_write_32(CH_REG(ch, 0x24), 0x0F00 | pan);
    g2_write_32(CH_REG(ch, 0x28), 0x0024); /* full volume, no filter */
    g2_write_32(CH_REG(ch, 0x00), LOOP | ADPCM_STREAM | (addr >> 16));
}

static void
key_on(void) {
    channel_setup(CH_LEFT, SPU_BASE, stereo ? 0x1F : 0);
    channel_setup(CH_RIGHT, SPU_BASE + CH_BYTES, 0x0F);
    g2_fifo_wait();
    if (stereo) {
        g2_write_32(CH_REG(CH_RIGHT, 0), KEY_ON | LOOP | ADPCM_STREAM | ((SPU_BASE + CH_BYTES) >> 16));
    }
    /* "execute" acts on every channel with its key on: both start on the same sample */
    g2_write_32(CH_REG(CH_LEFT, 0), KEY_EXECUTE | KEY_ON | LOOP | ADPCM_STREAM | (SPU_BASE >> 16));
}

/* Where the chip plays, in samples. The register is shared with the BIOS's driver, so the answer is only taken when it is near what the
 * clock says; `clock_pos` is corrected by it (the two clocks drift apart slowly). */
static uint32_t
play_position(uint32_t clock_pos) {
    irq_mask_t irq = irq_disable();
    uint32_t mon = g2_read_32(REG_MONITOR);
    g2_write_32(REG_MONITOR, (mon & ~0x3F00u) | (CH_LEFT << 8));
    g2_fifo_wait();
    timer_spin_delay_ns(25000); /* one sample: the chip shows the new channel */
    uint32_t pos = g2_read_32(REG_POSITION) & 0xFFFF;
    g2_write_32(REG_MONITOR, mon);
    irq_restore(irq);
    int32_t off = (int32_t)((pos - clock_pos) & (CH_SAMPLES - 1));
    off = off >= CH_SAMPLES / 2 ? off - CH_SAMPLES : off;
    return off > -2048 && off < 2048 ? pos : clock_pos;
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
    key_on();
    uint64_t t0 = timer_us_gettime64();
    int64_t drift = 0; /* samples: what the chip is ahead of the clock */
    while (!stop) {
        ring_fill();
        int64_t played = (int64_t)((timer_us_gettime64() - t0) * rate / 1000000u) + drift;
        uint32_t clock_pos = (uint32_t)played & (CH_SAMPLES - 1);
        int32_t off = (int32_t)((play_position(clock_pos) - clock_pos) & (CH_SAMPLES - 1));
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
    key_off();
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
    int want = found && sf_music[0] == MUSIC_ON;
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
