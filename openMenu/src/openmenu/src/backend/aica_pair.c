/* aica_pair: see aica_pair.h. */
#include <arch/irq.h>
#include <arch/timer.h>
#include <dc/g2bus.h>

#include "aica_pair.h"

#define CH_CLIP 61
#define CH_LEFT 62
#define CH_RIGHT 63
#define AICA(x) (0xA0700000u + (x))
#define CH_REG(ch, r) AICA((ch) * 0x80 + (r))
#define REG_MONITOR AICA(0x280C) /* bits 8..13: the channel whose position 0x2814 shows */
#define REG_POSITION AICA(0x2814)
#define KEY_EXECUTE 0x8000u
#define KEY_ON 0x4000u
#define LOOP 0x0200u

static uint32_t attenuation;
static int playing, muted, clip_on;

static uint32_t
loudness(void) {
    return (muted ? 255u : attenuation) << 8;
}

void
aica_pair_stop(void) {
    g2_fifo_wait();
    g2_write_32(CH_REG(CH_LEFT, 0), 0);
    g2_write_32(CH_REG(CH_RIGHT, 0), KEY_EXECUTE); /* "execute" acts on every channel: both stop */
    playing = 0;
}

static uint32_t
control(const aica_pair* p, uint32_t addr) {
    return LOOP | ((uint32_t)p->format << 7) | (addr >> 16);
}

static void
channel_setup(const aica_pair* p, int ch, uint32_t addr, uint32_t pan, uint32_t ctl, uint32_t loud) {
    uint32_t base = 5644800, freq;
    int octave = 7;
    while (p->rate < base && octave > -8) { /* rate = 44100 * 2^octave * (1 + fraction / 1024) */
        base >>= 1;
        octave--;
    }
    freq = ((uint32_t)(octave & 15) << 11) | (((p->rate << 10) / base) & 1023);
    g2_fifo_wait();
    g2_write_32(CH_REG(ch, 0x04), addr & 0xFFFF);
    g2_write_32(CH_REG(ch, 0x08), 0);
    g2_write_32(CH_REG(ch, 0x0C), p->samples - 1);
    g2_write_32(CH_REG(ch, 0x10), 0x1F); /* no volume envelope */
    g2_write_32(CH_REG(ch, 0x14), 0x1F); /* and off at once */
    g2_write_32(CH_REG(ch, 0x18), freq);
    g2_fifo_wait();
    g2_write_32(CH_REG(ch, 0x1C), 0);
    g2_write_32(CH_REG(ch, 0x20), 0);
    g2_write_32(CH_REG(ch, 0x24), 0x0F00 | pan);
    g2_write_32(CH_REG(ch, 0x28), 0x0024 | loud); /* no filter */
    g2_write_32(CH_REG(ch, 0x00), ctl);
}

void
aica_pair_start(const aica_pair* p) {
    const uint32_t right = p->base + p->ch_bytes;
    channel_setup(p, CH_LEFT, p->base, p->stereo ? 0x1F : 0, control(p, p->base), loudness());
    channel_setup(p, CH_RIGHT, right, 0x0F, control(p, right), loudness());
    g2_fifo_wait();
    if (p->stereo) {
        g2_write_32(CH_REG(CH_RIGHT, 0), KEY_ON | control(p, right));
    }
    /* "execute" acts on every channel with its key on: both start on the same sample */
    g2_write_32(CH_REG(CH_LEFT, 0), KEY_EXECUTE | KEY_ON | control(p, p->base));
    playing = 1;
}

uint32_t
aica_pair_position(const aica_pair* p, uint32_t clock_pos) {
    irq_mask_t irq = irq_disable();
    uint32_t mon = g2_read_32(REG_MONITOR);
    g2_write_32(REG_MONITOR, (mon & ~0x3F00u) | (CH_LEFT << 8));
    g2_fifo_wait();
    timer_spin_delay_ns(25000); /* one sample: the chip shows the new channel */
    uint32_t pos = g2_read_32(REG_POSITION) & 0xFFFF;
    g2_write_32(REG_MONITOR, mon);
    irq_restore(irq);
    int32_t off = (int32_t)((pos - clock_pos) & (p->samples - 1));
    off = off >= (int32_t)p->samples / 2 ? off - (int32_t)p->samples : off;
    return off > -2048 && off < 2048 ? pos : clock_pos;
}

static void
set_loudness(void) {
    if (playing) {
        g2_fifo_wait();
        g2_write_32(CH_REG(CH_LEFT, 0x28), 0x0024 | loudness());
        g2_write_32(CH_REG(CH_RIGHT, 0x28), 0x0024 | loudness());
    }
}

void
aica_pair_attenuate(int level) {
    attenuation = level < 0 ? 0 : level > 255 ? 255 : (uint32_t)level;
    set_loudness();
}

void
aica_pair_mute(int on) {
    if (muted != on) {
        muted = on;
        set_loudness();
    }
}

void
aica_clip_play(uint32_t addr, uint32_t samples, uint32_t rate) {
    const aica_pair one = {.format = AICA_PCM16, .base = addr, .samples = samples, .rate = rate};
    const uint32_t ctl = (uint32_t)AICA_PCM16 << 7 | addr >> 16; /* no loop */
    aica_clip_stop();
    channel_setup(&one, CH_CLIP, addr, 0, ctl, 0);
    g2_fifo_wait();
    g2_write_32(CH_REG(CH_CLIP, 0), KEY_EXECUTE | KEY_ON | ctl);
    clip_on = 1;
}

void
aica_clip_stop(void) {
    if (clip_on) {
        g2_fifo_wait();
        g2_write_32(CH_REG(CH_CLIP, 0), KEY_EXECUTE);
        clip_on = 0;
    }
}
