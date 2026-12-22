#ifndef OPENMENU_SAVEFILE_H
#define OPENMENU_SAVEFILE_H

#include <crayon_savefile/savefile.h>
#include <stdbool.h>
#include <time.h>
#include "sd_savefile.h"

void savefile_defaults();

uint8_t setup_savefile(crayon_savefile_details_t* details);

int8_t update_savefile(void** loaded_variables, crayon_savefile_version_t loaded_version,
                       crayon_savefile_version_t latest_version);

int8_t find_first_valid_savefile_device(crayon_savefile_details_t* details);
void savefile_init();
void savefile_close();

/* VMU LCD icon selection. Variant 0 is the plain set, 1 and 2 the Dreamcast
 * Now! offline and online sets. An owner draws the LCD itself and the library
 * then never restores the logo after a write. */
void savefile_set_lcd_variant(int variant);
const void* savefile_lcd_logo(void);
const void* savefile_lcd_access(void);
bool savefile_lcd_busy(void);
void savefile_set_lcd_busy(bool busy);
void savefile_set_lcd_owner(bool owned);
bool savefile_lcd_owned(void);

int8_t savefile_save();
/* Saves to where the settings live: the serial SD card when they were read from it, else the memory card they were read from. With Serial
 * VMU on always to the SD card (a memory card's content changes with every game then). Use this one for saves the user did not aim. */
int8_t savefile_save_home(void);

/* A checksum of every saved setting (the savefile's variables as they are in memory now): two equal values mean nothing was
 * changed in between, so a save would write the same bytes again. */
uint32_t savefile_content_hash(void);

/* Save/Load window helper functions */
int8_t savefile_get_device_status(int8_t device_id);
uint32_t savefile_get_device_version(int8_t device_id);
void savefile_refresh_device_info(void);
void savefile_refresh_single_device_info(int8_t device_id);
int8_t savefile_save_to_device(int8_t device_id);
int8_t savefile_load_from_device(int8_t device_id);
int8_t savefile_get_startup_device_id(void);
uint32_t savefile_get_save_size_blocks(void);
uint32_t savefile_get_device_free_blocks(int8_t device_id);

/* SD card support functions */
bool savefile_was_loaded_from_sd(void);
bool savefile_sd_available(void);
bool savefile_sd_unreadable(void);
SD_STATUS savefile_get_sd_status(void);
uint32_t savefile_get_sd_version(void);
int8_t savefile_save_to_sd(void);
int8_t savefile_load_from_sd(void);
void savefile_refresh_sd_status(void);

/* VMU time sync function */
int8_t sync_rtc_from_vmu(void);
bool vmu_time_sync_warning_pending(void);
void vmu_time_sync_warning_dismiss(void);

/* Positive status means the RTC was set but its checkpoint failed. */
typedef enum clock_sync_result {
    CLOCK_SYNC_OK = 0,
    CLOCK_SYNC_CHECKPOINT_FAILED = 1,
    CLOCK_SYNC_RTC_FAILED = -1,
    CLOCK_SYNC_STORAGE_FULL = -2,
    CLOCK_SYNC_STORAGE_ERROR = -3,
    CLOCK_SYNC_INVALID_TIME = -4
} clock_sync_result_t;

/* Sets the console clock to a local time and the flash ROM SYSCFG date with it (clock_sync_result_t). With no room for the date in the
 * flash the clock is left alone, as in 1.7.3. */
int8_t set_rtc_and_syscfg(time_t local_time);
/* The same for the date the user enters: the clock is set even when the flash cannot take the date. */
int8_t set_rtc_by_hand(time_t local_time);
bool clock_sync_storage_full(void);
bool clock_sync_warning_pending(void);
void clock_sync_warning_dismiss(void);

/* Writes the BIOS settings (language, sound, auto start from the BIOS RAM copy) to the flash, keeping the date. */
int8_t save_syscfg_settings(void);

/* openMenu 1.7.1's Clock extender: call once per frame; writes the clock's date to the flash once per run when on. */
void clock_extender_tick(void);


#endif // OPENMENU_SAVEFILE_H
