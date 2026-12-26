/* accessory: see accessory.h. */
#include "accessory.h"

#include <stdlib.h>
#include <string.h>

#include <arch/irq.h>
#include <arch/timer.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/maple/purupuru.h>
#include <dc/maple/sip.h>
#include <dc/sound/sound.h>
#include <dc/spu.h>
#include <kos/thread.h>

#include "backend/aica_pair.h"
#include "clip.h"
#include "input.h"
#include "sound.h"
#include "vm2/maple_abandon.h"

#define RATE 11025
#define SECONDS 5
#define SAMPLES (SECONDS * RATE)
#define KEY_US 3000000   /* a keyboard does not say how long Enter is held: this long */
#define ANSWER_US 700000 /* the microphone has to have started by then */
#define CLIP_BYTES ((SAMPLES * 2 + 31) & ~31)
#define CLIP_BASE (AICA_RAM_END - (128u << 10) - CLIP_BYTES) /* under the music's ring */
#define UPLOAD 8192 /* a frame */

static int slot = -1;
static enum { IDLE, SHAKE, START, RECORD, STOP, SEND, PLAY, SAY } state;
static uint64_t since;
static int by_key, note, said;

static int16_t* pcm;
static volatile int count, taking; /* samples there are; the interrupt may write */
static float loudest, level;
static int sent;

static int jolts;
static uint64_t next_jolt;
static volatile int jolt_out; /* the pack has not answered yet */
static maple_device_t* jolt_dev;

static maple_device_t*
device(uint32_t function) {
    maple_device_t* d = slot < 0 ? NULL : maple_enum_dev(slot / 2, slot % 2 + 1);
    return d && d->valid && (d->info.functions & function) ? d : NULL;
}

static uint32_t
us(void) {
    return (uint32_t)(timer_us_gettime64() - since);
}

static void
enter(int to) {
    state = to;
    since = timer_us_gettime64();
}

/* ---- the rumble pack ---- */

static void
jolt_done(maple_state_t* st, maple_frame_t* f) {
    (void)st;
    maple_frame_unlock(f);
    jolt_out = 0;
}

/* purupuru_rumble() without its waiting. Returns 1 when it is on its way. */
static int
jolt(maple_device_t* dev) {
    const purupuru_effect_t effect = {.motor = 1, .fpow = 7, .freq = 26, .inc = 1}; /* half a second, strong; every pack knows it */
    if (maple_frame_lock(&dev->frame) < 0) {
        return 0;
    }
    maple_frame_init(&dev->frame);
    uint32_t* buf = (uint32_t*)dev->frame.recv_buf;
    buf[0] = MAPLE_FUNC_PURUPURU;
    buf[1] = effect.raw;
    dev->frame.cmd = MAPLE_COMMAND_SETCOND;
    dev->frame.dst_port = dev->port;
    dev->frame.dst_unit = dev->unit;
    dev->frame.length = 2;
    dev->frame.callback = jolt_done;
    dev->frame.send_buf = buf;
    jolt_out = 1;
    jolt_dev = dev;
    maple_queue_frame(&dev->frame);
    return 1;
}

/* ---- the microphone ---- */

/* in the interrupt */
static void
heard(maple_device_t* dev, uint8* samples, size_t len) {
    (void)dev;
    int n = samples[-1]; /* how many of them are samples */
    n = n > (int)(len / 2) ? (int)(len / 2) : n;
    n = n > SAMPLES - count ? SAMPLES - count : n;
    if (taking && n > 0) {
        memcpy(pcm + count, samples, (size_t)n * 2);
        count += n;
    }
}

static int
held(void) {
    mouse_t m;
    if (by_key) {
        return us() < KEY_US;
    }
    input_mouse(&m);
    return (input_buttons() & CONT_A) || m.left;
}

static void
drop(void) {
    const irq_mask_t old = irq_disable();
    int16_t* p = pcm;
    taking = 0;
    pcm = NULL;
    irq_restore(old);
    free(p);
}

/* Everything off that is on; the microphone may need some frames to hear of it (1 until then) */
static int
quiet(void) {
    maple_device_t* mic = device(MAPLE_FUNC_MICROPHONE);
    taking = 0;
    aica_clip_stop();
    aica_pair_mute(0);
    if (mic && ((sip_state_t*)mic->status)->is_sampling) {
        (void)sip_stop_sampling(mic, 0); /* MAPLE_EAGAIN: the next frame */
        return 1;
    }
    return 0;
}

void
acc_pick(int s, int microphone, int from_keyboard) {
    if (state != IDLE && state != SHAKE && state != SAY && state != PLAY) {
        return;
    }
    if (state == PLAY) {
        (void)quiet();
        drop();
    }
    slot = s;
    note = BFS_NOTE_NONE;
    if (!microphone) {
        jolts = 2;
        next_jolt = 0;
        enter(SHAKE);
        return;
    }
    by_key = from_keyboard;
    if (!pcm) {
        pcm = (int16_t*)malloc(CLIP_BYTES);
    }
    count = 0;
    loudest = 1500.0f; /* a quiet room is not shown as loud */
    level = 0.0f;
    if (!pcm || !sound_ram_end() || sound_ram_end() > CLIP_BASE) {
        note = said = BFS_NOTE_FAILED;
        enter(SAY);
        return;
    }
    taking = 1;
    aica_pair_mute(1); /* no music in the recording, nor over it */
    enter(START);
}

void
acc_end(void) {
    for (int i = 0; i < 30 && quiet(); i++) {
        thd_sleep(17);
    }
    drop();
    state = IDLE;
}

void
acc_tick(bfs* fs, int shown) {
    static int fx_slot = -1;
    bfs_slot_fx fx = {1, 0.0f, 1.0f, 1.0f};
    maple_device_t* dev;

    if (jolt_out && timer_us_gettime64() > next_jolt + 1000000) { /* no answer: the frame is the console's again */
        maple_abandon_frame(&jolt_dev->frame);
        jolt_out = 0;
    }
    if (!shown && state != IDLE && state != STOP) { /* another screen */
        jolts = 0;
        note = BFS_NOTE_NONE;
        count = 0;
        enter(STOP);
    }
    switch (state) {
        case IDLE: break;
        case SHAKE:
            dev = device(MAPLE_FUNC_PURUPURU);
            if (dev && jolts && timer_us_gettime64() >= next_jolt && !jolt_out && jolt(dev)) {
                jolts--;
                next_jolt = timer_us_gettime64() + 400000;
            }
            fx.shake = us() < 700000 ? 1.0f : 1.0f - (float)(us() - 700000) / 250000.0f;
            if (!dev || us() > 940000) {
                enter(IDLE);
            }
            break;
        case START:
            dev = device(MAPLE_FUNC_MICROPHONE);
            if (dev && ((sip_state_t*)dev->status)->is_sampling) {
                enter(RECORD);
            } else if (!dev || us() > ANSWER_US) {
                note = said = BFS_NOTE_FAILED;
                enter(STOP);
            } else if (dev->frame.state == MAPLE_FRAME_VACANT) {
                (void)sip_set_sample_type(dev, SIP_SAMPLE_16BIT_SIGNED);
                (void)sip_set_frequency(dev, SIP_SAMPLE_11KHZ);
                (void)sip_set_gain(dev, SIP_DEFAULT_GAIN);
                (void)sip_start_sampling(dev, heard, 0);
            }
            break;
        case RECORD: {
            const int n = count;
            for (int i = n > 400 ? n - 400 : 0; i < n; i++) {
                const float v = pcm[i] < 0 ? -(float)pcm[i] : (float)pcm[i];
                loudest = v > loudest && n > RATE / 25 ? v : loudest;
            }
            note = BFS_NOTE_RECORDING;
            level = clip_follow(level, n > RATE / 25 ? clip_level(pcm, n, n, loudest) : 0.0f);
            fx.ball = 1.0f + 0.9f * level;
            if (!held() || n >= SAMPLES || us() > (SECONDS + 1) * 1000000u || !device(MAPLE_FUNC_MICROPHONE)) {
                enter(STOP);
            }
            break;
        }
        case STOP:
            if (quiet() && us() < 1000000) {
                break;
            }
            if (count == 0 || !shown) {
                drop();
                enter(note == BFS_NOTE_FAILED ? SAY : shown && note == BFS_NOTE_RECORDING ? SAY : IDLE);
                note = said = state == IDLE ? BFS_NOTE_NONE : note == BFS_NOTE_FAILED ? BFS_NOTE_FAILED : BFS_NOTE_SILENT;
            } else if (clip_finish(pcm, count, RATE) <= 0.0f) {
                drop();
                note = said = BFS_NOTE_SILENT;
                enter(SAY);
            } else {
                aica_pair_mute(1);
                sent = 0;
                level = 0.0f;
                enter(SEND);
            }
            break;
        case SEND: { /* into the sound chip, a piece a frame */
            const int all = (count * 2 + 31) & ~31;
            const int n = all - sent > UPLOAD ? UPLOAD : all - sent;
            spu_memload(CLIP_BASE + (uint32_t)sent, (uint8_t*)pcm + sent, (size_t)n);
            sent += n;
            note = BFS_NOTE_PLAYING;
            if (sent >= all) {
                aica_clip_play(CLIP_BASE, (uint32_t)count, RATE);
                enter(PLAY);
            }
            break;
        }
        case PLAY: {
            const int at = (int)((uint64_t)us() * RATE / 1000000u);
            level = clip_follow(level, clip_level(pcm, count, at + 256, 28000.0f));
            fx.size = 1.0f + 0.35f * level;
            if (at > count + RATE / 10) {
                (void)quiet();
                drop();
                note = BFS_NOTE_NONE;
                enter(IDLE);
            }
            break;
        }
        case SAY:
            if (us() > 2500000) {
                note = BFS_NOTE_NONE;
                enter(IDLE);
            } else {
                note = said;
            }
            break;
    }
    if (fx_slot >= 0) {
        bfs_set_slot_fx(fs, fx_slot, NULL);
        fx_slot = -1;
    }
    if (state != IDLE && state != SAY) {
        fx_slot = slot;
        bfs_set_slot_fx(fs, slot, &fx);
    }
    bfs_set_slot_note(fs, bfs_slot_at(fs) == slot ? note : BFS_NOTE_NONE);
}
