#pragma once
#include <arch/irq.h>
#include <dc/maple.h>

/* Gives up on a request frame that got no answer in time. The frame has to leave the maple queue as well as become vacant:
 * a frame that is vacant but still queued can never be locked again (maple_frame_lock refuses a queued frame), and since this
 * is the device's own frame, which the controller's polling uses too, the controller would stop answering for good. */
static inline void
maple_abandon_frame(maple_frame_t* f) {
    irq_mask_t old = irq_disable();
    if (f->state != MAPLE_FRAME_VACANT) {
        (void)maple_queue_remove(f);
        f->callback = NULL;
        f->state = MAPLE_FRAME_VACANT;
    }
    irq_restore(old);
}
