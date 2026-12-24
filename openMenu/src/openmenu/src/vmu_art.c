/*
 * vmu_art: the VMU art carousel. See vmu_art.h.
 *
 * One engine renders everything on the VMU LCD: the swirl base, a focused menu
 * icon, or - while the Dreamcast Now! screen is up - a cycling sequence of stat
 * cards (the focused icon, then ONLINE, GAMES and the top games as big 3D-digit
 * numbers). Whenever the shown card changes - a new menu selection, or the next
 * stat - the old card slides out while the new slides in, and everything keeps
 * its gentle wag throughout.
 *
 * Threads: the menu's thread only decides what is shown (vmu_art_tick). A thread below it draws the picture and sends it: KOS waits for
 * each card's answer, up to a frame per VMU, which the menu must not. The two meet at a card's one maple frame, see __wrap_vmu_block_read.
 *
 * Ownership: a save (savefile_lcd_busy) still pauses us. Otherwise this owns the
 * LCD; dcnow_vmu now only feeds data and the "online screen wanted" flag.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <arch/timer.h>
#include <dc/maple.h>
#include <dc/maple/vmu.h>
#include <kos/mutex.h>
#include <kos/sem.h>
#include <kos/thread.h>
#include <crayon_savefile/peripheral.h>
#include <openmenu_savefile.h>

#include <bios_page.h>

#include "backend/dcnow_vmu.h"
#include "vmu_art.h"
#include "vmu_carousel.h"
#include "vmu_lcd_utils.h"

#include <openmenu_vmu_waves.h>      /* vmu_waves (the swirl base)  */
#include <openmenu_vmu_icons.h>      /* vmu_icon_frames + vmu_icon_slot */

#define VMU_ART_STEP   10            /* frames between animation steps (~6 fps) */
#define SLIDE_PX       12            /* slide distance per step (48 / 12 = 4 steps) */
#define ONLINE_CARD_MS 2500          /* dwell per online stat card */
#define GAME_CARDS_MAX 4             /* most game cards in the online rotation */

typedef enum { CARD_SWIRL, CARD_ICON, CARD_STAT } card_kind;

typedef struct {
    card_kind kind;
    int model;          /* CARD_ICON */
    char label[16];     /* CARD_STAT (game codes fit; the font clips on screen) */
    char number[8];     /* CARD_STAT */
} card_t;

static int req_model = 0;            /* focused menu-icon model (0 = none) */
static card_t cur;                   /* the settled card */
static bool have_cur = false;
static bool sliding = false;
static int slide_off = 0;
static card_t slide_to;
static int wag = 0, step_ctr = 0;
static uint64_t online_started = 0;
static int online_idx = 0;
static bool owns = false, force = true;

/* What the drawing thread is to show: written by the menu, under job_lock */
typedef struct {
    card_t from, to;    /* `to` only while they slide */
    bool sliding;
    int off, wag;
    unsigned redraw;    /* counts vmu_art_redraw(): send it even if the picture is the same */
} job_t;
static mutex_t job_lock = MUTEX_INITIALIZER;
static semaphore_t job_sem = SEM_INITIALIZER(0);
static job_t job;
static bool job_new;               /* a job the thread has not taken yet */
static unsigned redraws;
static kthread_t* worker;
static volatile bool may_draw;     /* the LCD is ours */
static volatile bool drawing;      /* the thread is between its look at may_draw and the last card */

void
vmu_art_init(void) {
    req_model = 0; have_cur = false; sliding = false; slide_off = 0;
    wag = 0; step_ctr = 0; online_started = 0; online_idx = 0;
    owns = false; force = true;
}

void vmu_art_set_waves(void) { req_model = 0; }

/* The clock of the Settings rows is an empty ring at this size (its hands get lost): the main menu's alarm clock stands for it. */
#define MODEL_SETTINGS_CLOCK (43 + BPAGE_ICON_BIOS(1))
#define MODEL_ALARM_CLOCK    3

void
vmu_art_set_model(int model) {
    req_model = model == MODEL_SETTINGS_CLOCK ? MODEL_ALARM_CLOCK : model;
}

/* ---- cards ---- */
static bool
card_eq(const card_t* a, const card_t* b) {
    if (a->kind != b->kind) return false;
    if (a->kind == CARD_ICON) return a->model == b->model;
    if (a->kind == CARD_STAT) return !strcmp(a->label, b->label) && !strcmp(a->number, b->number);
    return true;
}

/* The content layer for a card (no gradient): bits + its cover/footprint. */
static void
render_content(const card_t* c, int w,
               uint8_t bits[VMU_PX_H][VMU_PX_W], uint8_t cov[VMU_PX_H][VMU_PX_W]) {
    if (c->kind == CARD_STAT) {
        vmu_content_stat(bits, cov, c->label, c->number, w);
        return;
    }
    if (c->kind == CARD_ICON) {
        int slot = vmu_icon_slot(c->model);
        if (slot >= 0) {
            int f = vmu_icon_pose[w % VMU_ICON_FRAMES];
            vmu_unpack(bits, vmu_icon_frames[slot][f]);
            vmu_unpack(cov, vmu_icon_cov[slot][f]);
            return;
        }
    }
    {   /* swirl base / fallback */
        int f = w % VMU_WAVES_FRAMES;
        vmu_unpack(bits, vmu_waves[f]);
        vmu_unpack(cov, vmu_waves_cov[f]);
    }
}

static int
online_cards_count(void) {
    int g = dcnow_vmu_game_count();
    if (g < 0) g = 0;
    if (g > GAME_CARDS_MAX) g = GAME_CARDS_MAX;
    return 1 + 2 + g;            /* lead icon + ONLINE + GAMES + top games */
}

static void
clamp3(char* out, int cap, int v) {
    if (v < 0) v = 0;
    if (v > 999) v = 999;
    snprintf(out, cap, "%d", v);
}

static void
online_card(int i, card_t* t) {
    memset(t, 0, sizeof(*t));
    if (i == 0) { t->kind = CARD_ICON; t->model = req_model; return; }
    if (i == 1) {
        t->kind = CARD_STAT; snprintf(t->label, sizeof(t->label), "ONLINE");
        clamp3(t->number, sizeof(t->number), dcnow_vmu_online_total());
        return;
    }
    if (i == 2) {
        t->kind = CARD_STAT; snprintf(t->label, sizeof(t->label), "GAMES");
        clamp3(t->number, sizeof(t->number), dcnow_vmu_game_count());
        return;
    }
    {
        char code[16];
        int cnt = dcnow_vmu_game(i - 3, code, sizeof(code));
        if (cnt < 0) { online_card(1, t); return; }
        t->kind = CARD_STAT;
        snprintf(t->label, sizeof(t->label), "%s", code);
        clamp3(t->number, sizeof(t->number), cnt);
    }
}

static void
build_target(card_t* t, bool online) {
    memset(t, 0, sizeof(*t));
    if (online) {
        online_card(online_idx, t);
    } else if (req_model) {
        t->kind = CARD_ICON; t->model = req_model;
    } else {
        t->kind = CARD_SWIRL;
    }
}

/* ---- the drawing thread ---- */
static void
compose(const job_t* j, uint8_t frame[192]) {
    static uint8_t pix[VMU_PX_H][VMU_PX_W], bits[VMU_PX_H][VMU_PX_W], cov[VMU_PX_H][VMU_PX_W];

    vmu_bg(pix); /* the gradient never moves */
    render_content(&j->from, j->wag, bits, cov);
    vmu_place(pix, bits, cov, j->sliding ? -j->off : 0); /* the old content slides left */
    if (j->sliding) {
        render_content(&j->to, j->wag, bits, cov);
        vmu_place(pix, bits, cov, VMU_PX_W - j->off); /* the new one comes from the right */
    }
    vmu_pack(frame, pix);
}

static void*
draw_main(void* unused) {
    static uint8_t frame[192] __attribute__((aligned(4))), last[192] __attribute__((aligned(4)));
    unsigned last_redraw = ~0u;
    (void)unused;

    for (;;) {
        job_t j;
        sem_wait(&job_sem);
        mutex_lock(&job_lock);
        bool fresh = job_new;
        j = job;
        job_new = false;
        mutex_unlock(&job_lock);
        if (!fresh) {
            continue;
        }
        compose(&j, frame);
        if (j.redraw == last_redraw && memcmp(frame, last, sizeof(frame)) == 0) {
            continue;
        }
        bool all = true;
        for (int i = 0; i < 8; i++) {
            /* looked at again before every card: a save or a game start may have begun meanwhile */
            drawing = true;
            if (!may_draw || savefile_lcd_busy()) {
                drawing = false;
                all = false;
                break;
            }
            maple_device_t* dev = maple_enum_dev(i / 2, 1 + i % 2);
            if (dev && dev->valid && (dev->info.functions & MAPLE_FUNC_LCD)) {
                vmu_draw_lcd_auto(dev, frame);
            }
            drawing = false;
        }
        if (all) {
            memcpy(last, frame, sizeof(last));
            last_redraw = j.redraw;
        } else {
            last_redraw = j.redraw - 1; /* not all have it: the next one is sent whatever it is */
        }
    }
    return NULL;
}

/* KOS has one maple frame per card and gives up at once (MAPLE_EAGAIN) while it is in use: a block read, the access picture or the beep of a
 * save would fail when a picture is just on its way to the same card. They wait for it instead. (Block writes wait by themselves, the clock
 * read of openmenu_savefile.c tries again.) */
#define CARD_WAIT_MS 600 /* KOS gives a card 500 ms to take a picture */

int __real_vmu_block_read(maple_device_t* dev, uint16_t blocknum, uint8_t* buffer);
int __real_vmu_draw_lcd(maple_device_t* dev, const void* bitmap);
int __real_vmu_beep_raw(maple_device_t* dev, uint32_t beep);

int
__wrap_vmu_block_read(maple_device_t* dev, uint16_t blocknum, uint8_t* buffer) {
    int rc;
    for (int ms = 0; (rc = __real_vmu_block_read(dev, blocknum, buffer)) == MAPLE_EAGAIN && ms < CARD_WAIT_MS; ms++) {
        thd_sleep(1);
    }
    return rc;
}

int
__wrap_vmu_draw_lcd(maple_device_t* dev, const void* bitmap) {
    int rc;
    for (int ms = 0; (rc = __real_vmu_draw_lcd(dev, bitmap)) == MAPLE_EAGAIN && ms < CARD_WAIT_MS; ms++) {
        thd_sleep(1);
    }
    return rc;
}

int
__wrap_vmu_beep_raw(maple_device_t* dev, uint32_t beep) {
    int rc;
    for (int ms = 0; (rc = __real_vmu_beep_raw(dev, beep)) == MAPLE_EAGAIN && ms < CARD_WAIT_MS; ms++) {
        thd_sleep(1);
    }
    return rc;
}

/* ---- the menu's side ---- */
void
vmu_art_tick(void) {
    if (savefile_lcd_busy()) { force = true; redraws++; return; }
    if (!worker) {
        worker = thd_create(1, draw_main, NULL);
        if (!worker) return; /* the plain icon stays */
        thd_set_prio(worker, PRIO_DEFAULT + 4); /* below the menu */
    }
    if (!owns) { owns = true; savefile_set_lcd_owner(true); may_draw = true; force = true; redraws++; }

    bool online = dcnow_vmu_screen_active();
    if (online) {
        uint64_t now = timer_ms_gettime64();
        if (online_started == 0) online_started = now;
        if (now - online_started >= ONLINE_CARD_MS) {
            online_started = now;
            if (++online_idx >= online_cards_count()) online_idx = 0;
        }
    } else {
        online_started = 0; online_idx = 0;
    }

    card_t target;
    build_target(&target, online);
    if (!have_cur) {
        cur = target; have_cur = true; force = true;
    } else if (sliding) {
        slide_to = target;                         /* track the latest destination */
    } else if (!card_eq(&target, &cur)) {
        slide_to = target; sliding = true; slide_off = 0;
    }

    if (++step_ctr < VMU_ART_STEP && !force) return;
    step_ctr = 0;
    force = false;
    wag++;
    if (sliding && (slide_off += SLIDE_PX) >= VMU_PX_W) {
        cur = slide_to; sliding = false; slide_off = 0;
    }

    mutex_lock(&job_lock);
    job.from = cur;
    job.to = slide_to;
    job.sliding = sliding;
    job.off = slide_off;
    job.wag = wag;
    job.redraw = redraws;
    bool waiting = job_new; /* the last one was never taken (many cards): this one replaces it */
    job_new = true;
    mutex_unlock(&job_lock);
    if (!waiting) sem_signal(&job_sem);
}

void
vmu_art_redraw(void) {
    force = true;
    redraws++;
}

void
vmu_art_release(void) {
    if (!owns) return;
    may_draw = false;
    while (drawing) thd_sleep(1); /* a picture on its way: about a frame */
    owns = false; have_cur = false; sliding = false;
    savefile_set_lcd_owner(false);
    crayon_peripheral_vmu_display_icon(crayon_peripheral_dreamcast_get_screens(), (void*)savefile_lcd_logo());
}
