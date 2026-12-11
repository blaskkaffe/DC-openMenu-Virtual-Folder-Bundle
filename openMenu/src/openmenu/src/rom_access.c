/*
 * rom_access: see rom_access.h.
 */
#include <malloc.h>
#include <string.h>

#include <arch/irq.h>
#include <dc/flashrom.h>
#include <kos/mutex.h>

#include <bios_rom.h>

#include "rom_access.h"

extern mutex_t _g1_ata_mutex; /* KOS (cdrom.c): held for every GD-ROM command, a DMA read included */

const uint8_t* om_rom_base = (const uint8_t*)0xA0000000u;

void
om_g1_lock(void) {
    if (!irq_inside_int()) {
        mutex_lock(&_g1_ata_mutex);
    }
}

void
om_g1_unlock(void) {
    if (!irq_inside_int()) {
        mutex_unlock(&_g1_ata_mutex);
    }
}

int
om_rom_copy(void) {
    uint8_t* copy;

    if (om_rom_base != (const uint8_t*)0xA0000000u) {
        return 0;
    }
    copy = (uint8_t*)memalign(32, BIOS_ROM_SIZE);
    if (!copy) {
        return -1;
    }
    om_g1_lock();
    memcpy(copy, (const void*)0xA0000000u, BIOS_ROM_SIZE);
    om_g1_unlock();
    om_rom_base = copy;
    return 0;
}

/* ---- flashrom_*() under the G1 lock (the calls are redirected here by -Wl,--wrap) ---------------------------------- */

int __real_flashrom_info(int part, int* start_out, int* size_out);
int __real_flashrom_read(int offset, void* buffer_out, int bytes);
int __real_flashrom_write(int offset, void* buffer, int bytes);
int __real_flashrom_delete(int offset);
int __real_flashrom_get_block(int partid, int blockid, uint8* buffer_out);
int __real_flashrom_get_syscfg(flashrom_syscfg_t* out);
int __real_flashrom_get_region(void);
int __real_flashrom_get_ispcfg(flashrom_ispcfg_t* out);
int __real_flashrom_get_pw_ispcfg(flashrom_ispcfg_t* out);

#define LOCKED(call)                                                                                                   \
    do {                                                                                                               \
        int rv_;                                                                                                       \
        om_g1_lock();                                                                                                  \
        rv_ = (call);                                                                                                  \
        om_g1_unlock();                                                                                                \
        return rv_;                                                                                                    \
    } while (0)

int
__wrap_flashrom_info(int part, int* start_out, int* size_out) {
    LOCKED(__real_flashrom_info(part, start_out, size_out));
}

int
__wrap_flashrom_read(int offset, void* buffer_out, int bytes) {
    LOCKED(__real_flashrom_read(offset, buffer_out, bytes));
}

int
__wrap_flashrom_write(int offset, void* buffer, int bytes) {
    LOCKED(__real_flashrom_write(offset, buffer, bytes));
}

int
__wrap_flashrom_delete(int offset) {
    LOCKED(__real_flashrom_delete(offset));
}

int
__wrap_flashrom_get_block(int partid, int blockid, uint8* buffer_out) {
    LOCKED(__real_flashrom_get_block(partid, blockid, buffer_out));
}

int
__wrap_flashrom_get_syscfg(flashrom_syscfg_t* out) {
    LOCKED(__real_flashrom_get_syscfg(out));
}

int
__wrap_flashrom_get_region(void) {
    LOCKED(__real_flashrom_get_region());
}

int
__wrap_flashrom_get_ispcfg(flashrom_ispcfg_t* out) {
    LOCKED(__real_flashrom_get_ispcfg(out));
}

int
__wrap_flashrom_get_pw_ispcfg(flashrom_ispcfg_t* out) {
    LOCKED(__real_flashrom_get_pw_ispcfg(out));
}
