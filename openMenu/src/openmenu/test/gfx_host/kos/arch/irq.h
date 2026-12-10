#pragma once
typedef int irq_mask_t;
static inline irq_mask_t irq_disable(void) { return 0; }
static inline void irq_restore(irq_mask_t m) { (void)m; }
