/*
 * File: launch.c
 * Mount a GDEMU disc image and hand control to the game.
 *
 * The launch path of the full openMenu (1.7.1): Dreamcast games through the loader, other discs through the BIOS,
 * PlayStation discs through Bleem! or Bloom from the menu disc, and the game's ID sent to a VM2, VMU Pro, USB4Maple or
 * Pico2Maple as its Settings row says. Also openMenu 1.7.3's start with CodeBreaker cheats (PELICAN.BIN) and its exits to the
 * BIOS menu. The Serial VMU restore that can go before all of them is in serial_vmu.c.
 */
#include <malloc.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include <arch/arch.h>
#include <dc/cdrom.h>
#include <dc/maple.h>
#include <kos.h>
#include <kos/thread.h>

#include <openmenu_settings.h>

#include "accessory.h"
#include "backend/bgm.h"
#include "backend/radio.h"
#include "backend/cb_loader.h"
#include "backend/controls.p1.h"
#include "backend/gdemu_sdk.h"
#include "backend/gdmenu_binary.h"
#include "bloader.h"
#include "history.h"
#include "launch.h"
#include "online.h"
#include "sound.h"
#include "vmu_art.h"
#include "vm2/vm2_api.h"

/* VM2 and friends: the memory cards that switch to a game's own card when they are told its ID (openMenu 1.7.1's
 * vm2_rescan / vm2_send_id_to_all, Settings > VM2 game ID). */
#define VM2_MAX_DEVICES 8

static int
vm2_find(maple_device_t* found[VM2_MAX_DEVICES]) {
    int n = 0;
    for (int i = 0; i < 8 && n < VM2_MAX_DEVICES; i++) {
        maple_device_t* vmu = maple_enum_type(i, MAPLE_FUNC_MEMCARD);
        if (vmu && vmu->valid && check_vm2_present(vmu)) {
            found[n++] = vmu;
        }
    }
    return n;
}

int
launch_vm2_count(void) {
    maple_device_t* found[VM2_MAX_DEVICES];
    return vm2_find(found);
}

static void
vm2_send_game_id(const gd_item* disc) {
    maple_device_t* found[VM2_MAX_DEVICES];
    if (sf_vm2_send_all[0] == VM2_SEND_OFF) {
        return;
    }
    int n = vm2_find(found);
    for (int i = 0; i < n; i++) {
        vm2_set_id(found[i], disc->product, disc->name);
        if (sf_vm2_send_all[0] == VM2_SEND_FIRST) {
            break;
        }
    }
}

/* At start: the menu's own card in the devices that switch cards by ID. The switch can take them off the bus for a moment. */
void
launch_vm2_menu_id(void) {
    maple_device_t* found[VM2_MAX_DEVICES];
    int n = vm2_find(found);
    for (int i = 0; i < n; i++) {
        int port = found[i]->port, unit = found[i]->unit;
        vm2_set_id(found[i], "openmenu", NULL);
        thd_sleep(200);
        for (int wait = 0; !maple_enum_dev(port, unit) && wait < 100; wait++) { /* two seconds at most */
            thd_sleep(20);
        }
    }
    if (n > 0) {
        thd_sleep(1000);
    }
}

/* A plain exit to the BIOS: "DCBIOS" to the real VM2s (not the others), as 1.7.3. */
static void
vm2_send_bios_id(void) {
    maple_device_t* found[VM2_MAX_DEVICES];
    int n = vm2_find(found);
    for (int i = 0; i < n; i++) {
        if (!strcmp(get_vmu_type_name(found[i]), "VM2")) {
            vm2_set_id(found[i], "DCBIOS", NULL);
        }
    }
}

/* ---- PlayStation discs: Bleem! (BLEEM.BIN) or Bloom (BLOOM.BIN) from the menu disc, as openMenu 1.7.1 starts them */
static int psx_use_bloom;

int
launch_bloom_available(void) {
    static int known = -1;
    if (known < 0) {
        file_t f = fs_open("/cd/BLOOM.BIN", O_RDONLY);
        known = f != -1;
        if (known) {
            fs_close(f);
        }
    }
    return known;
}

void
launch_set_psx_emulator(int bloom) {
    psx_use_bloom = bloom && launch_bloom_available();
}

int
launch_psx_emulator(void) {
    return psx_use_bloom;
}

/* A program read into a 32 byte aligned buffer; NULL if it is not on the menu disc. */
static uint8_t*
load_program(const char* path, uint32_t* size) {
    file_t fd = fs_open(path, O_RDONLY);
    if (fd == -1) {
        return NULL;
    }
    *size = (uint32_t)fs_total(fd);
    uint8_t* buf = *size ? memalign(32, *size) : NULL;
    if (buf && fs_read(fd, buf, *size) != (ssize_t)*size) {
        free(buf);
        buf = NULL;
    }
    fs_close(fd);
    return buf;
}

/* Wait for the GDEMU to present the newly selected image. 0 when it is ready, -1 after ten seconds without. */
static int
wait_cd_ready(const gd_item* disc) {
    /* Audio CDs and other non-game images never pass cdrom_reinit(). */
    if (!strcmp(disc->type, "other")) {
        thd_sleep(100);
        return 0;
    }

    for (int i = 0; i < 500; i++) {
        if (cdrom_reinit() == ERR_OK) {
            return 0;
        }
        thd_sleep(20);
    }
    return -1;
}

/* Put the disc's image in the GDEMU and wait until it is there. 0 on success. */
static int
select_image(const gd_item* disc) {
    if (gdemu_set_img_num((uint16_t)disc->slot_num) != 0) {
        return -1;
    }
    return wait_cd_ready(disc);
}

/* The network is let go and the game's music file closed; the disc in the drive can change after this. */
static void
leave_disc(void) {
    vmu_art_release();  /* the plain VMU icon, not a frozen animation frame */
    acc_end();
    radio_shutdown();
    bgm_shutdown();
    online_shutdown(); /* as the main branch: the modem or adapter is let go before the image changes */
}

/* To the BIOS menu, as Settings > Exit to BIOS says. */
static void
exit_through_bios(void) {
    if (sf_bios_3d[0] == BIOS_3D_STANDARD) {
        arch_menu();
    }

    bloader_cfg_t* cfg = (bloader_cfg_t*)&bloader_data[bloader_size - sizeof(bloader_cfg_t)];
    cfg->enable_wide = 0;

    maple_device_t* cont = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    if (cont && !strncmp("Dreamcast Fishing Controller", cont->info.product_name, 28)) {
        cfg->enable_3d = 0;
    } else {
        cfg->enable_3d = (sf_bios_3d[0] == BIOS_3D_ALTERNATE_3D) ? 1 : 0;
    }

    arch_exec_at(bloader_data, bloader_size, 0xacf00000);
}

void
launch_disc(const gd_item* disc) {
    if (!disc) {
        return;
    }

    int psx = !strcmp(disc->type, "psx");
    uint8_t* emu = NULL;
    uint32_t emu_size = 0;
    if (psx) { /* the emulator first: without it there is nothing to start */
        emu = load_program(psx_use_bloom ? "/cd/BLOOM.BIN" : "/cd/BLEEM.BIN", &emu_size);
        if (!emu) {
            return;
        }
    }

    /* the image first: if it cannot be selected or does not come up, the caller says so (no entry in the recently
     * played list, the menu's sound still running; an online connection has been let go) */
    leave_disc();
    if (select_image(disc) != 0) {
        free(emu);
        return;
    }
    history_record(disc);
    sound_shutdown(); /* the next program must not inherit a running sound driver */

    if (psx) {
        ((uint16_t*)0xAC000198)[0] = 0xFF86; /* as 1.7.1 */
        if (!psx_use_bloom && emu_size > 0x7079C + (uint32_t)altctrl_size && emu_size > 0x1CA70) {
            for (int i = 0; i < altctrl_size; i++) {
                emu[i + 0x7079C] = altctrl_data[i]; /* Bleem!'s alternative controls */
            }
            emu[0x49E6] = 0x06; /* restart the emulator: A+B+X+Y+down */
            emu[0x49E7] = 0x0E; /* back to the menu: A+B+X+Y+Start */
            emu[0x1CA70] = 1;
        }
        arch_exec(emu, emu_size);
        return;
    }
    if (strcmp(disc->type, "other") != 0) {
        vm2_send_game_id(disc);
    }

    if (!strcmp(disc->type, "other")) {
        exit_through_bios();
        return;
    }

    ldr_params_t param;
    memset(&param, 0, sizeof(param));
    param.region_free = 1;
    param.force_vga = 1;
    param.IGR = 1;
    param.boot_intro = (sf_boot_mode[0] == BOOT_MODE_FULL || sf_boot_mode[0] == BOOT_MODE_ANIMATION) ? 1 : 0;
    param.sega_license = (sf_boot_mode[0] == BOOT_MODE_FULL || sf_boot_mode[0] == BOOT_MODE_LICENSE) ? 1 : 0;

    if (!strncmp(disc->region, "JUE", 3)) {
        param.game_region = (int)(((uint8_t*)0x8C000072)[0] & 7);
    } else {
        switch (disc->region[0]) {
            case 'J': param.game_region = 0; break;
            case 'U': param.game_region = 1; break;
            case 'E': param.game_region = 2; break;
            default: param.game_region = (int)(((uint8_t*)0x8C000072)[0] & 7); break;
        }
    }

    int status = 0, disc_type = 0;
    cdrom_get_status(&status, &disc_type);
    param.disc_type = disc_type == CD_GDROM;

    param.need_game_fix = (!strncmp(disc->name, "PSO VER.2", 9) || !strncmp(disc->name, "SONIC ADVENTURE 2", 18)) ? 1 : 0;

    /* BIOS revision specific patch of the boot ROM's disc check. */
    if (!strncmp((char*)0x8c0007CC, "1.004", 5)) {
        ((uint32_t*)0xAC000E20)[0] = 0;
    } else if (!strncmp((char*)0x8c0007CC, "1.01d", 5) || !strncmp((char*)0x8c0007CC, "1.01c", 5)) {
        ((uint32_t*)0xAC000E1C)[0] = 0;
    }

    ((uint32_t*)0xAC0000E4)[0] = -3;

    memcpy((void*)0xACCFFF00, &param, 32);

    arch_exec(gdmenu_loader, gdmenu_loader_length);
}

/* ---- CodeBreaker cheats (PELICAN.BIN and CHEATS/ on the menu disc), openMenu 1.7.3's dreamcast_launch_cb ---- */

int
launch_cheats_available(void) {
    static int known = -1;
    if (known < 0) {
        file_t f = fs_open("/cd/PELICAN.BIN", O_RDONLY);
        known = f != FILEHND_INVALID;
        if (known) {
            fs_close(f);
        }
    }
    return known;
}

#define CHEAT_HEADER 640
#define CHEAT_MAX (1024 * 1024)

/* The codes of the game, else the general list; NULL when there are none. *size gets their length. */
static uint8_t*
load_cheats(const gd_item* disc, uint32_t* size) {
    char path[48];
    uint8_t* codes = NULL;
    snprintf(path, sizeof(path), "/cd/cheats/%s.bin", disc->product);
    file_t fd = disc->product[0] ? fs_open(path, O_RDONLY) : FILEHND_INVALID;
    if (fd == FILEHND_INVALID) {
        fd = fs_open("/cd/cheats/FCDCHEATS.BIN", O_RDONLY);
    }
    *size = 0;
    if (fd == FILEHND_INVALID) {
        return NULL;
    }
    uint32_t total = (uint32_t)fs_total(fd);
    uint8_t* whole = total > CHEAT_HEADER + 4 && total <= CHEAT_MAX ? memalign(32, total) : NULL;
    if (whole && fs_read(fd, whole, total) == (ssize_t)total && !memcmp(whole, "XploderDC Cheats", 16)) {
        codes = whole + CHEAT_HEADER;
        *size = total - CHEAT_HEADER;
        if (!((uint32_t*)codes)[0]) {
            codes = NULL;
        }
    }
    fs_close(fd);
    if (!codes) {
        free(whole);
        *size = 0;
    }
    return codes; /* never freed: the next program takes the memory over */
}

void
launch_cheats(const gd_item* disc) {
    uint32_t cb_size = 0, cheat_size = 0;
    uint8_t* cb = disc ? load_program("/cd/PELICAN.BIN", &cb_size) : NULL;
    if (!cb || cb_size < 310786 * 2) { /* the patches below reach that far */
        free(cb);
        return;
    }
    uint8_t* codes = load_cheats(disc, &cheat_size);

    leave_disc();
    if (select_image(disc) != 0) {
        free(cb);
        return;
    }
    history_record(disc);
    sound_shutdown();
    if (strcmp(disc->type, "other") != 0) {
        vm2_send_game_id(disc);
    }

    ((uint16_t*)0xAC000198)[0] = 0xFF86;

    int status = 0, disc_type = 0;
    uint16_t* pelican = (uint16_t*)cb;
    cdrom_get_status(&status, &disc_type);

    if (codes) {
        pelican[128] = 0;
        pelican[129] = 0x90;
        pelican[10818] = (uint16_t)cheat_size;
        pelican[10819] = (uint16_t)(cheat_size >> 16);
        pelican[10820] = 0;
        pelican[10821] = 0x8CD0;
        memcpy((void*)0xACD00000, codes, cheat_size);
    }

    if (disc_type != CD_GDROM) {
        CDROM_TOC toc;
        cdrom_read_toc(&toc, false);
        uint32_t lba = cdrom_locate_data_track(&toc);

        pelican[4067] = 0x711F;
        pelican[4074] = 0xE500;
        pelican[4302] = (uint16_t)lba;
        pelican[4303] = (uint16_t)(lba >> 16);
        pelican[472] = 0x0009;
        pelican[4743] = 0x0018;
        pelican[4745] = 0x0018;
        pelican[5261] = 0x0008;
        pelican[5433] = 0x0009;
        pelican[5436] = 0x0009;
        pelican[5438] = 0x0008;
        pelican[5460] = 0x0009;
        pelican[5472] = 0x0009;
        pelican[5511] = 0x0008;
        pelican[310573] = 0x64C3;
        pelican[310648] = 0x0009;
        pelican[310666] = 0x0009;
        pelican[310708] = 0x0018;
        pelican[310784] = 0x0000;
        pelican[310785] = 0x8CE1;

        memcpy((void*)0xACE10000, cb_loader_data, cb_loader_size);
    }

    arch_exec(cb, cb_size);
}

void
launch_exit_to_bios(const gd_item* disc, int mount, int send_id) {
    leave_disc();
    if (disc && mount) {
        select_image(disc); /* an image that does not come up: the BIOS shows what is in the drive */
        history_record(disc);
    }
    if (disc && send_id) {
        vm2_send_game_id(disc);
    } else if (!disc) {
        vm2_send_bios_id();
    }
    sound_shutdown();
    exit_through_bios();
}
