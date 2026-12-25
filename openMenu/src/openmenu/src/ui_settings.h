/*
 * ui_settings: the launcher's settings as a registry of rows. Logic only; the front end draws
 * them as tabs with a scrollable list each (bios_page).
 *
 * A row is a choice of one of a few named values, changed in place (uis_edit_*), or an action.
 * Each row belongs to a group (a tab) and has a one-line help text. Rows can be starred: those
 * are the quick settings.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* The tabs. uis_open_group makes a group's rows the ones the calls below count (0 .. uis_count() - 1). */
#define UIS_GROUPS 6
void uis_open_group(int group);
const char* uis_group_name(int group);
const char* uis_group_help(int group);
int uis_group_icon(int group); /* UIS_ICON_* */
/* A row by its uis_row_key, whatever group is open: every call that takes a row takes this too. */
#define UIS_KEY(key) (1000 + (key))

/* Quick settings: the starred rows. uis_star: 1 now starred, 0 not any more, -1 there are NP_QUICK (netprefs.h) already, -2 not a row with
 * choices. uis_quick writes the rows that show now (as UIS_KEY numbers, NP_QUICK at most) and returns how many. */
int uis_starred(int row);
int uis_star(int row);
int uis_quick(int* out);

/* Change the value of a row in place: begin (0: it has no choices), step or go to a choice (uis_value shows it, and what can be seen or heard
 * at once follows), end with keep 1 or 0 (the old value again). Nothing is written to a card before uis_edit_end. */
int uis_edit_begin(int row);
int uis_editing(void);
void uis_edit_step(int delta);
void uis_edit_to(int choice);
void uis_edit_end(int keep);

/* uis_count rows are the open group's. The Internet screen's Settings page shows uis_net_count rows from uis_net_first on, with the
 * same calls (label, value, uis_change, uis_commit). */
int uis_count(void);
/* Look for the devices some rows need (a VM2 or the like, a mouse); call before opening the Settings list. */
void uis_refresh_devices(void);
/* Rows come and go (Serial VMU, its slots, the VMU game ID): a row's lasting number, and where the row with that number is now, -1 when
 * it is hidden. After uis_set() / uis_change() the count and the cursor's place may be others. */
int uis_row_key(int row);
int uis_find_key(int key);
/* The Serial VMU setting from another screen (the File screen's VMU menu), with what follows from it. */
void uis_set_serial_vmu(int setting);
/* Once the save file is read: Serial VMU and the VMU game ID are never both on. */
void uis_check_vmu(void);
int uis_net_first(void);
int uis_net_count(void);

const char* uis_label(int row);
const char* uis_group(int row);
const char* uis_help(int row);

/* Choices of a row */
int uis_choice_count(int row);
const char* uis_choice_name(int row, int choice);
int uis_get(int row);
void uis_set(int row, int choice);

/* Name of the current value */
const char* uis_value(int row);

/* Rows that are not a choice but open something: the date and time editor, the About box. */
enum { UIS_ACTION_NONE, UIS_ACTION_DATETIME, UIS_ACTION_ABOUT, UIS_ACTION_VMUCLOCK, UIS_ACTION_BENCH, UIS_ACTION_SAVELOAD, UIS_ACTION_CREDITS };

/* Run an action that does its work at once (the memory card clock); the result shows as the row value. */
void uis_run(int row);
int uis_action(int row);

/* Icon of a group: the numbers are those of BPAGE_ICON_* in bios_page.h (handed to the page as they are). */
enum {
    UIS_ICON_LANGUAGE = 0, /* the lips */
    UIS_ICON_CLOCK = 1,
    UIS_ICON_SOUND = 2,    /* the speaker */
    UIS_ICON_OTHER = 3,    /* the question mark */
    UIS_ICON_VMU = 20,
    UIS_ICON_PAD = 21,     /* the controller */
    UIS_ICON_GLOBE = 22,
    UIS_ICON_PHONE = 23,
    UIS_ICON_DISC = 25,    /* the GD-ROM disc */
    UIS_ICON_TV = 29
};

/* Step to the next/previous choice (wraps). */
void uis_change(int row, int delta);

/* Write the changes to the save file. Returns 0 on success. */
int uis_commit(void);
/* Remember the settings as they are now (when the Settings screen opens): uis_commit() then writes the save file only if
 * something was changed since. Writing it to the memory card or SD takes a good part of a second in which the menu stands
 * still (every block waits for a vblank), so leaving Settings without a change must not do it. */
void uis_snapshot(void);

/* The .beat time after the header clock is on (Settings > Clock > .beat time). */
int uis_beat(void);
int uis_radio(void); /* the Music button is the web radio */
void uis_clock_migrate(void);

/* Settings from the [BIOSMENU] section of /cd/DEFAULTS.INI when "Card defaults" is on (see ui_settings.c). Call once at
 * start, after the save file was read. Returns how many were taken. */
int uis_apply_card_defaults(void);

/* The menu background: the BIOS gradient (top and bottom, ARGB) changed by the Background and Dark mode rows. */
void uis_background(uint32_t* top, uint32_t* bottom);
/* Dark mode and the colour of the background's waves (see bg_palette.h): the header bar turns dark grey, the clock white. */
int uis_dark(void);
uint32_t uis_wave_tint(void);
int uis_background_choice(void); /* the chosen colour (bg_palette.h), the one being tried while it is changed */
/* DEFAULTS.INI, [MISC] serial_sd_warning=1: a start without a serial SD card is to be reported (known after uis_apply_card_defaults). */
int uis_sd_warning(void);
