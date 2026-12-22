/*
 * File: main.c
 * openMenu with a BIOS-style front end: boot, list the games on the GDEMU SD card,
 * launch one. The online features are the full openMenu's (see online.h); its themes and music are left out.
 *
 * If the console's boot ROM is a revision we know, the menu is built from its own
 * models, textures and scripts (see bios_rom / bios_engine). Otherwise a plain
 * text list is shown.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <arch/timer.h>
#include <dc/biosfont.h>
#include <dc/maple.h>
#include <dc/video.h>
#include <kos.h>

#include <backend/gd_list.h>
#include <bios_rom.h>
#include <openmenu_savefile.h>
#include <openmenu_settings.h>

#include "rom_access.h"
#include "dbglog.h"
#include "favorites.h"
#include "serial_log.h"
#include "launch.h"
#include "online.h"
#include "ui_bios.h"
#include "video.h"
#include "ui_fallback.h"
#include "ui_settings.h"

int
main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    dbglog_boot("main", (unsigned)timer_ms_gettime64());
#ifdef THD_SCHED_HZ
    /* KOS only switches to a thread woken by an interrupt at the next scheduler tick (or when the running thread sleeps or
     * yields). The menu thread is woken by the PVR each frame; with the default 100 Hz a busy worker (a parser, a disc read)
     * could keep it waiting up to 10 ms. At 1000 Hz that is at most 1 ms. */
    thd_set_hz(1000);
#endif
    serial_log_banner();
    maple_wait_scan();
    dbglog_boot("maple", (unsigned)timer_ms_gettime64());

    video_init();
    dbglog_boot("video", (unsigned)timer_ms_gettime64());
    bfont_set_encoding(BFONT_CODE_ISO8859_1);

    /* The boot ROM is memory mapped (uncached) at 0xA0000000; the menu works from a copy in RAM (rom_access.h: a disc
     * read by DMA and a ROM read must not meet), which is cached memory too. */
    static bios_rom rom;
    char status[64];
    (void)om_rom_copy();
    int rom_err = bios_rom_init(&rom, om_rom_base, BIOS_ROM_SIZE);
    if (rom_err == BIOS_ROM_OK) {
        snprintf(status, sizeof(status), "BIOS %s", rom.revision);
    } else {
        snprintf(status, sizeof(status), "BIOS ROM not usable (error %d)", rom_err);
    }

    dbglog_boot("rom", (unsigned)timer_ms_gettime64());
    launch_vm2_menu_id(); /* before the save file is read: the card in such a device may be another one after it */
    savefile_init();
    uis_apply_card_defaults(); /* the card's [BIOSMENU] defaults (stock Card Manager), before online_boot reads them */
    uis_check_vmu();
    dbglog_boot("save", (unsigned)timer_ms_gettime64());

    if (list_read_default() == 0) {
        list_folder_init();
        list_set_folder_root(); /* folders first; sorted as the Sort setting says */
        favorites_init();
        uis_clock_migrate(); /* .beat clock of an older build: from the shared save file to this menu's own */
    }
    dbglog_boot("list", (unsigned)timer_ms_gettime64());

    if (rom_err == BIOS_ROM_OK) {
        ui_bios_run(&rom); /* only returns if the PVR cannot be set up */
    }
    online_boot(); /* the plain screen has no menu to start it from */
    ui_fallback_run(status);

    savefile_close();
    return 0;
}
