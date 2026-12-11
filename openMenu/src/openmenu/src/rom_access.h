/*
 * rom_access: the boot ROM and the flash sit on the G1 bus with the GD-ROM drive. KOS 2.2 reads the disc by G1 DMA, and
 * while a DMA runs a read of the ROM or the flash returns garbage (and can spoil the DMA's data). The menu reads its
 * models, scripts, textures, sounds and font from the ROM all the time, so it works from a copy in RAM, made once at
 * start-up. The few flash accesses (settings, ISP data, the log) wait for the drive instead: every flashrom_*() call is
 * routed through a wrapper that holds KOS's G1 lock (linker --wrap, see CMakeLists.txt), as KOS's own disc reads do.
 */
#ifndef ROM_ACCESS_H
#define ROM_ACCESS_H

#include <stddef.h>
#include <stdint.h>

/* The boot ROM: the RAM copy, or the ROM itself (0xA0000000) when there was no memory for one. */
extern const uint8_t* om_rom_base;

/* Copies the 2 MiB boot ROM into RAM (before the first disc read). 0, or -1 when it stays in place. */
int om_rom_copy(void);

/* KOS's G1 lock: no disc read (DMA or PIO) runs while it is held. Not from an interrupt. */
void om_g1_lock(void);
void om_g1_unlock(void);

#endif
