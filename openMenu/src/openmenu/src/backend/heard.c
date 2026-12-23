/* heard: see heard.h. */
#include <malloc.h>
#include <string.h>

#include <arch/timer.h>
#include <kos/mutex.h>

#include "heard.h"

static mutex_t lock = MUTEX_INITIALIZER;
static int16_t* kept;
static struct {
    uint64_t t0;
    int64_t drift, written;
    uint32_t rate;
} at_now;

int
heard_open(void) {
    kept = kept ? kept : memalign(32, HEARD * sizeof(*kept));
    return kept != NULL;
}

void
heard_put(uint32_t at, const int16_t* pcm, int n, int stereo) {
    if (!kept) {
        return;
    }
    for (int i = 0; i < n; i++) {
        kept[(at + (uint32_t)i) & (HEARD - 1)] = stereo ? (int16_t)((pcm[2 * i] + pcm[2 * i + 1]) >> 1) : pcm[i];
    }
}

void
heard_note(uint64_t t0, int64_t drift, int64_t written, uint32_t rate) {
    mutex_lock(&lock);
    at_now.t0 = t0, at_now.drift = drift, at_now.written = written, at_now.rate = rate;
    mutex_unlock(&lock);
}

int
heard_now(int16_t* out, int n) {
    mutex_lock(&lock);
    const uint64_t t0 = at_now.t0;
    const int64_t drift = at_now.drift, written = at_now.written;
    const uint32_t rate = at_now.rate;
    mutex_unlock(&lock);
    /* from here on, not up to here: the picture is seen a frame or two later, and what was heard may be overwritten already */
    const int64_t played = t0 ? (int64_t)((timer_us_gettime64() - t0) * rate / 1000000u) + drift : 0;
    if (!t0 || !kept || played < 0 || played + n > written) {
        memset(out, 0, (size_t)n * sizeof(*out));
        return 0;
    }
    const uint32_t at = (uint32_t)played & (HEARD - 1), first = HEARD - at < (uint32_t)n ? HEARD - at : (uint32_t)n;
    memcpy(out, kept + at, first * sizeof(*out));
    memcpy(out + first, kept, ((uint32_t)n - first) * sizeof(*out));
    return (int)rate;
}
