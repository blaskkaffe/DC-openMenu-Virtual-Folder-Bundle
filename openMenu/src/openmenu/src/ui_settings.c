/* ui_settings: the launcher's settings, see ui_settings.h. */
#include <ctype.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <ini.h>

#include <openmenu_savefile.h>
#include <openmenu_settings.h>

#include <time.h>
#include <dc/maple.h>
#include <dc/maple/vmu.h>

#include "backend/bgm.h"
#include "bg_palette.h"
#include "clock.h"
#include "favorites.h"
#include "launch.h"
#include "netprefs.h"
#include "serial_log.h"
#include "sound.h"
#include "ui_settings.h"
#include "vm2/p2m_api.h"

typedef struct {
    int action;        /* UIS_ACTION_*, 0 for a choice */
    int icon;          /* -1 digit, 0..3 BIOS icon */
    const char* group;
    const char* label; /* up to about 20 characters */
    const char* help;  /* up to about 40 characters */
    uint8_t** var;     /* points at the saved setting (a pointer into the save file buffer) */
    int count;
    const char* const* names;
    int sysoff;        /* nonzero: the choice is a byte of the BIOS system settings at 0x8C000078 + sysoff */
    int live;          /* nonzero: a setting of the Pico2Maple firmware (P2M_*), read from and written to the device */
} row_def;

/* The Pico2Maple's own settings (dc1 API, p2m_api.h): shown at the end of the Settings list while one is plugged in. */
enum { P2M_NONE, P2M_BRIGHT, P2M_FLIP, P2M_ICONS, P2M_SLOT, P2M_LAYOUT, P2M_AUTO, P2M_COUNT };
#define P2M_ROWS (P2M_COUNT - 1)
static const char* const p2m_bright_names[] = {"0%", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%"};
static const char* const p2m_flip_names[] = {"Normal", "Flipped"};
static const char* const p2m_icon_names[] = {"BIOS icons 0-9", "Card image"};
static const char* const p2m_slot_names[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "Game ID"};
static const char* const p2m_layout_names[] = {"Standard", "All", "Twin", "Fight", "Custom"};
static const char* const p2m_auto_names[] = {"On", "Off"};

static const char* const sort_modes[] = {"A-Z", "SD card order", "Release year"}; /* sf_sort 0, 1 (SORT_NAME), 2 (SORT_DATE) */
static const char* const multidisc_modes[] = {"Show all discs", "Compact"};
static const char* const multidisc_groups[] = {"Anywhere", "Same folder only"};
static const char* const recent_modes[] = {"Off", "Last 10", "Last 20", "Last 30", "Last 40", "Last 50"}; /* as 1.7.1 */
static const char* const on_off[] = {"Off", "On"};
static const char* const clock_modes[] = {"On (12-Hour)", "On (24-Hour)", "Off"}; /* sf_clock, as openMenu 1.7.1 */
static const char* const serial_vmu_modes[] = {"Off", "On (A1)", "On (A2)", "On (B1)", "On (B2)", "On (C1)", "On (C2)", "On (D1)", "On (D2)"}; /* as 1.7.1 */
static const char* const mouse_speeds[] = {"Slow", "Medium", "Fast"};
static const char* const vm2_modes[] = {"Send to all", "Send to first", "Off"};
static const char* const aspect_modes[] = {"4:3", "16:9"};
static const char* const boot_modes[] = {"Full", "License only", "Animation only", "Fast"};
static const char* const disc_exit[] = {"Standard", "Alternate", "Alternate 3D"};
/* the main branch's choice names */
static const char* const online_modes[] = {"Off", "On (Manual Connect)", "On (Auto-Connect)"};
static const char* const refresh_modes[] = {"Off", "10 seconds", "20 seconds", "30 seconds", "45 seconds", "60 seconds"};
static const char* const time_sync_modes[] = {
    "Off",         "On (UTC-12)",    "On (UTC-11)", "On (UTC-10)",    "On (UTC-9:30)",  "On (UTC-9)",     "On (UTC-8)",
    "On (UTC-7)",  "On (UTC-6)",     "On (UTC-5)",  "On (UTC-4)",     "On (UTC-3:30)",  "On (UTC-3)",     "On (UTC-2)",
    "On (UTC-1)",  "On (UTC+0)",     "On (UTC+1)",  "On (UTC+2)",     "On (UTC+3)",     "On (UTC+3:30)",  "On (UTC+4)",
    "On (UTC+4:30)", "On (UTC+5)",   "On (UTC+5:30)", "On (UTC+5:45)", "On (UTC+6)",    "On (UTC+6:30)",  "On (UTC+7)",
    "On (UTC+8)",  "On (UTC+8:45)",  "On (UTC+9)",  "On (UTC+9:30)",  "On (UTC+10)",    "On (UTC+10:30)", "On (UTC+11)",
    "On (UTC+12)", "On (UTC+12:45)", "On (UTC+13)", "On (UTC+14)"};

/* the BIOS settings */
static const char* const languages[] = {"Japanese", "English", "German", "French", "Spanish", "Italian"};
static const char* const sound_modes[] = {"Stereo", "Mono"};
static const char* const autostart_modes[] = {"On", "Off"};

/* This menu's own settings: the choice is bits of favorites_flags() (favorites.h), not OPENMENU.SYS. The bytes only give the rows a
 * variable to point at (so the card defaults can name them); uis_get / uis_set read and write the flags. */
static const char* const bg_modes[] = {"BIOS blue", "Green", "Orange", "Purple", "Red", "Grey"}; /* bg_palette.c */
static const char* const jp_logo_modes[] = {"Original", "English"};
static const char* const music_button_modes[] = {"CD player", "Web radio"};
static const char* const saver_modes[] = {"Off", "1 minute", "3 minutes", "5 minutes", "10 minutes", "20 minutes", "30 minutes"};
static const uint8_t saver_minutes[] = {0, 1, 3, 5, 10, 20, 30}; /* kept in netprefs.h's part of the file */
static uint8_t saver_byte[1];
static uint8_t* saver_var = saver_byte;
static uint8_t bg_byte[1], dark_byte[1], jplogo_byte[1], beat_byte[1], radio_byte[1];
static uint8_t* beat_var = beat_byte;
static uint8_t* bg_var = bg_byte;
static uint8_t* dark_var = dark_byte;
static uint8_t* jplogo_var = jplogo_byte;
static uint8_t* radio_var = radio_byte;

/* To add a setting, add a row here (and the choice names above). The rows run in the order of the Settings list; the last NET_ROWS rows
 * are not in it, the Internet screen shows them (uis_net_first). */
static const row_def rows[] = {
    /* the BIOS settings come first, as in the BIOS menu; the bytes live in the BIOS's RAM copy of the system settings and
     * are written to the flash with the clock */
    {0, UIS_ICON_LANGUAGE, "BIOS", "Language", "Language of the BIOS messages", NULL, 6, languages, 5},
    {0, UIS_ICON_SOUND, "BIOS", "Sound", "Stereo or mono output", NULL, 2, sound_modes, 6},
    {0, UIS_ICON_SOUND, "BIOS", "Play BGM", "The background music on the card", &sf_music, MUSIC_END + 1, on_off},
    {0, UIS_ICON_OTHER, "BIOS", "Auto start", "Start the disc in the drive at power on", NULL, 2, autostart_modes, 7},
    /* everything about the clock and the date, one group: the BIOS clock, the header clock, and the three ways to keep it right */
    {UIS_ACTION_DATETIME, UIS_ICON_CLOCK, "Clock and date", "Date and time", "Set the clock of the console", NULL, 0, NULL, 0},
    {0, UIS_ICON_CLOCK, "Clock and date", "Clock", "The header clock (shared with openMenu 1.7)", &sf_clock, CLOCK_END + 1, clock_modes},
    {0, UIS_ICON_CLOCK, "Clock and date", ".beat time", "After the clock; zone from Online time sync", &beat_var, 2, on_off},
    {UIS_ACTION_VMUCLOCK, UIS_ICON_CLOCK, "Clock and date", "Memory card clock", "Set the clock of the memory cards", NULL, 0, NULL, 0},
    {0, UIS_ICON_CLOCK, "Clock and date", "Clock extender", "Keep the date in flash at each start", &sf_clock_extender, CLOCK_EXTENDER_END + 1,
     on_off},
    {0, UIS_ICON_CLOCK, "Clock and date", "VMU time sync", "Set the clock from a VMU at start", &sf_vmu_time_sync, VMU_TIME_SYNC_END + 1, on_off},
    {0, UIS_ICON_CLOCK, "Clock and date", "Online time sync", "Set the clock from the internet", &sf_online_time_sync, ONLINE_TIME_SYNC_END + 1,
     time_sync_modes},
    {0, -1, "Display", "Aspect ratio", "16:9 is squeezed for wide TVs", &sf_aspect, ASPECT_END + 1, aspect_modes},
    {0, -1, "Display", "Background", "Colour of the menu background", &bg_var, BG_PALETTE_COUNT, bg_modes},
    {0, -1, "Display", "Dark mode", "Dim the background", &dark_var, 2, on_off},
    {0, -1, "Display", "Screensaver", "Time without input; follows the music", &saver_var, 7, saver_modes},
    {0, -1, "Display", "Japanese logos", "Japanese games' feature logos", &jplogo_var, 2, jp_logo_modes},
    {0, UIS_ICON_DISC, "Game list", "Game order", "Order of the games", &sf_sort, 3, sort_modes},
    {0, UIS_ICON_DISC, "Game list", "Multi-disc games", "List every disc or one entry per set", &sf_multidisc, MULTIDISC_END + 1,
     multidisc_modes},
    {0, UIS_ICON_DISC, "Game list", "Disc sets from", "Where the other discs are looked for", &sf_multidisc_grouping,
     MULTIDISC_GROUPING_END + 1, multidisc_groups},
    {0, UIS_ICON_DISC, "Game list", "Recently played", "Games in the Recent button's list", &sf_recently_played, RECENTLY_PLAYED_END + 1,
     recent_modes},
    {0, UIS_ICON_DISC, "Game list", "Remember last game", "Start browsing where you left off", &sf_remember_last_game,
     REMEMBER_LAST_GAME_END + 1, on_off},
    {0, UIS_ICON_VMU, "Game list", "Serial VMU", "Each game's VMU image kept on the serial SD card", &sf_serial_vmu, SERIAL_VMU_END + 1,
     serial_vmu_modes},
    {0, UIS_ICON_VMU, "Game list", "Serial VMU Slots", "Five VMU images per game, asked at each start", &sf_serial_vmu_multislot,
     SERIAL_VMU_MULTISLOT_END + 1, on_off},
    {0, UIS_ICON_DISC, "Starting games", "Boot animation", "What the BIOS shows before a game", &sf_boot_mode, BOOT_MODE_END + 1, boot_modes},
    {0, UIS_ICON_DISC, "Starting games", "Exit to BIOS", "How other discs return to the BIOS", &sf_bios_3d, BIOS_3D_END + 1, disc_exit},
    {0, UIS_ICON_SOUND, "System", "VMU beep on save", "The VMU beeps when a save is written", &sf_beep, BEEP_END + 1, on_off},
    {0, UIS_ICON_VMU, "System", "VM2 game ID", "Tell VM2, VMU Pro and co. the game", &sf_vm2_send_all, VM2_SEND_END + 1, vm2_modes},
    {0, UIS_ICON_PAD, "System", "Mouse cursor speed", "Speed of the mouse pointer", &sf_mouse_cursor_speed, MOUSE_SPEED_END + 1, mouse_speeds},
    {0, UIS_ICON_PAD, "System", "Mouse scroll speed", "Speed of the mouse wheel", &sf_mouse_scroll_speed, MOUSE_SPEED_END + 1, mouse_speeds},
    {UIS_ACTION_SAVELOAD, UIS_ICON_VMU, "System", "Save/Load", "Settings to or from a memory card or the SD card", NULL, 0, NULL},
    /* the main branch's online (DC Now) setting, same values: Off, On, Auto-connect. While it is on, the third main
     * Internet sheet can be opened (START on the main menu). It stays here: the Internet screen only exists once it is on. */
    {0, -1, "Internet", "Online features", "On: START in the main menu: Internet", &sf_dcnow, DCNOW_END + 1, online_modes},
    {0, UIS_ICON_SOUND, "Internet", "Music button", "Web radio turns Online features on", &radio_var, 2, music_button_modes},
    {0, -1, "Other", "Card defaults", "Use DEFAULTS.INI [BIOSMENU] at start", &sf_honor_defaults, HONOR_DEFAULTS_END + 1,
     on_off},
    {UIS_ACTION_BENCH, -1, "Other", "Performance test", "Scripted run, results on serial port", NULL, 0, NULL},
    {UIS_ACTION_ABOUT, UIS_ICON_OTHER, "Other", "About", "Version and credits", NULL, 0, NULL},
    {0, UIS_ICON_VMU, "Pico2Maple", "Display brightness", "Brightness of the OLED screen", NULL, 11, p2m_bright_names, 0, P2M_BRIGHT},
    {0, UIS_ICON_VMU, "Pico2Maple", "Flip display", "Turn the OLED screen 180 degrees", NULL, 2, p2m_flip_names, 0, P2M_FLIP},
    {0, UIS_ICON_VMU, "Pico2Maple", "Memory card icons", "BIOS icons 0-9 per slot, or the card image", NULL, 2, p2m_icon_names, 0, P2M_ICONS},
    {0, UIS_ICON_VMU, "Pico2Maple", "Memory card slot", "The slot the console sees (or the game's)", NULL, 11, p2m_slot_names, 0, P2M_SLOT},
    {0, UIS_ICON_PAD, "Pico2Maple", "Pad layout", "Button layout of the USB pad", NULL, 5, p2m_layout_names, 0, P2M_LAYOUT},
    {0, UIS_ICON_PAD, "Pico2Maple", "Keyboard/mouse switch", "Switch by itself to the one being used", NULL, 2, p2m_auto_names, 0, P2M_AUTO},
    /* shown on the Internet screen's Settings page */
    {0, -1, "Internet", "Player list refresh", "How often the online lists update", &sf_dcnow_refresh, DCNOW_REFRESH_END + 1,
     refresh_modes},
    {0, -1, "Internet", "VMU online status", "Online status on the VMU screen", &sf_dcnow_vmu, DCNOW_VMU_END + 1, on_off},
    {0, UIS_ICON_CLOCK, "Internet", "Online time sync", "Set the clock from the internet", &sf_online_time_sync, ONLINE_TIME_SYNC_END + 1,
     time_sync_modes},
};

#define NET_ROWS 3
#define NUM_ROWS ((int)(sizeof(rows) / sizeof(rows[0])))

#define VALID(r) ((r) >= 0 && (r) < NUM_ROWS)

/* the Pico2Maple found when the Settings screen was opened, and what it said */
static maple_device_t* p2m_dev;
static uint8_t p2m_val[P2M_COUNT];

static const char*
p2m_key(int live) {
    static const char* const keys[P2M_COUNT] = {"", "display.brightness", "display.flip", "vmu.icons", "vmu.slot", "port.self.layout",
                                                 "port.self.switch.auto"};
    return keys[live];
}

/* text of a choice as the firmware writes it, and the other way round (-1 when it is none of them) */
static void
p2m_text(int live, int choice, char* out, size_t cap) {
    static const char* const flip[] = {"normal", "flipped"};
    static const char* const icons[] = {"bios", "image"};
    static const char* const layout[] = {"standard", "all", "twin", "fight", "custom"};
    static const char* const onoff[] = {"on", "off"};
    switch (live) {
        case P2M_BRIGHT: snprintf(out, cap, "%d", choice * 10); break;
        case P2M_FLIP: snprintf(out, cap, "%s", flip[choice & 1]); break;
        case P2M_ICONS: snprintf(out, cap, "%s", icons[choice & 1]); break;
        case P2M_SLOT:
            if (choice >= 10) snprintf(out, cap, "gameid");
            else snprintf(out, cap, "%d", choice + 1);
            break;
        case P2M_LAYOUT: snprintf(out, cap, "%s", layout[choice % 5]); break;
        default: snprintf(out, cap, "%s", onoff[choice & 1]); break;
    }
}

static int
p2m_parse(int live, const char* v) {
    static const char* const flip[] = {"normal", "flipped"};
    static const char* const icons[] = {"bios", "image"};
    static const char* const layout[] = {"standard", "all", "twin", "fight", "custom"};
    static const char* const onoff[] = {"on", "off"};
    const char* const* list = NULL;
    int n = 0;
    switch (live) {
        case P2M_BRIGHT: return (atoi(v) + 5) / 10 > 10 ? 10 : (atoi(v) + 5) / 10;
        case P2M_SLOT: return !strncasecmp(v, "game", 4) ? 10 : (atoi(v) >= 1 && atoi(v) <= 10 ? atoi(v) - 1 : 0);
        case P2M_FLIP: list = flip, n = 2; break;
        case P2M_ICONS: list = icons, n = 2; break;
        case P2M_LAYOUT: list = layout, n = 5; break;
        default: list = onoff, n = 2; break;
    }
    for (int i = 0; i < n; i++) {
        if (!strcasecmp(v, list[i])) {
            return i;
        }
    }
    return 0;
}

/* ---- Which rows show ----------------------------------------------------------------------------------------------------
 * The front end counts the rows that show: 0 .. uis_count() - 1, and the Internet screen's from uis_net_first() on. ROW() gives the entry
 * of rows[] for such a number, -1 for none. The rules are openMenu 1.7.3's: Serial VMU needs the serial SD card and excludes the VMU game
 * ID (and the other way round), which needs a device that takes one; its Slots only while it is on. */
static int shown[NUM_ROWS];
static int shown_count = -1;
static int have_vm2, have_mouse;

static int
row_shows(int r) {
    uint8_t** v = rows[r].var;
    int vm2_on = have_vm2 && sf_vm2_send_all[0] != VM2_SEND_OFF;
    if (rows[r].live) {
        return p2m_dev != NULL;
    }
    if (v == &sf_serial_vmu) {
        return savefile_sd_available() && !vm2_on;
    }
    if (v == &sf_serial_vmu_multislot) {
        return savefile_sd_available() && !vm2_on && sf_serial_vmu[0] != SERIAL_VMU_OFF;
    }
    if (v == &sf_vm2_send_all) {
        return have_vm2 && sf_serial_vmu[0] == SERIAL_VMU_OFF;
    }
    if (v == &sf_mouse_cursor_speed || v == &sf_mouse_scroll_speed) {
        return have_mouse;
    }
    if (v == &sf_music) {
        return bgm_available();
    }
    return 1;
}

static void
build_shown(void) {
    shown_count = 0;
    for (int r = 0; r < NUM_ROWS - NET_ROWS; r++) {
        if (row_shows(r)) {
            shown[shown_count++] = r;
        }
    }
}

static int
ROW(int row) {
    if (shown_count < 0) {
        build_shown();
    }
    if (row >= 0 && row < shown_count) {
        return shown[row];
    }
    return row >= NUM_ROWS - NET_ROWS && row < NUM_ROWS ? row : -1;
}

/* Serial VMU and the VMU game ID exclude each other: `kept` is the one the user has just set, or NULL (Serial VMU wins, as 1.7.3). */
static void
vmu_exclusive(uint8_t** kept) {
    if (kept == &sf_vm2_send_all && sf_vm2_send_all[0] != VM2_SEND_OFF) {
        sf_serial_vmu[0] = SERIAL_VMU_OFF;
    } else if (sf_serial_vmu[0] != SERIAL_VMU_OFF) {
        sf_vm2_send_all[0] = VM2_SEND_OFF;
    }
    if (sf_serial_vmu[0] == SERIAL_VMU_OFF) {
        sf_serial_vmu_multislot[0] = SERIAL_VMU_MULTISLOT_OFF;
    }
}

void
uis_set_serial_vmu(int setting) {
    sf_serial_vmu[0] = (uint8_t)setting;
    vmu_exclusive(&sf_serial_vmu);
}

void
uis_check_vmu(void) {
    vmu_exclusive(NULL);
}

/* Look for the devices some rows need and read a Pico2Maple's settings; call when the Settings screen opens, before uis_count(). */
void
uis_refresh_devices(void) {
    p2m_dev = p2m_find();
    for (int i = P2M_BRIGHT; p2m_dev && i < P2M_COUNT; i++) {
        char v[32];
        if (p2m_get(p2m_dev, p2m_key(i), v, sizeof(v)) == 0) {
            p2m_val[i] = (uint8_t)p2m_parse(i, v);
        }
    }
    have_vm2 = launch_vm2_count() > 0;
    have_mouse = maple_enum_type(0, MAPLE_FUNC_MOUSE) != NULL;
    build_shown();
}

int
uis_count(void) {
    ROW(0); /* makes the list */
    return shown_count;
}

int
uis_row_key(int row) {
    return ROW(row);
}

int
uis_find_key(int key) {
    for (int i = 0; i < uis_count(); i++) {
        if (shown[i] == key) {
            return i;
        }
    }
    return -1;
}

int
uis_net_first(void) {
    return NUM_ROWS - NET_ROWS;
}

int
uis_net_count(void) {
    return NET_ROWS;
}

const char*
uis_label(int row) {
    row = ROW(row);
    return VALID(row) ? rows[row].label : "";
}

const char*
uis_group(int row) {
    row = ROW(row);
    return VALID(row) ? rows[row].group : "";
}

const char*
uis_help(int row) {
    row = ROW(row);
    return VALID(row) ? rows[row].help : "";
}

int
uis_choice_count(int row) {
    row = ROW(row);
    return VALID(row) ? rows[row].count : 0;
}

const char*
uis_choice_name(int row, int choice) {
    row = ROW(row);
    return VALID(row) && choice >= 0 && choice < rows[row].count ? rows[row].names[choice] : "?";
}

#define SYS(r) (((volatile uint8_t*)0x8C000078)[rows[r].sysoff])

static int sys_dirty;
static char vmu_result[24] = "";

/* The .beat time after the header clock: a flag of this menu's own file (favorites.h). The clock itself is written as the BIOS does
 * (clock_header_text), so OPENMENU.SYS's sf_clock (1.7.1's format choice) is left as it is for the other themes. */
int
uis_beat(void) {
    return (favorites_flags() & FORK_FLAG_BEAT) != 0;
}

/* An older build of this menu saved the .beat choices as sf_clock 3 and 4 (the loader turned them into 12 / 24 hour and noted it): move
 * that to the flag. Call once the favorites file is read. */
void
uis_clock_migrate(void) {
    if (sf_clock_legacy) {
        favorites_set_flags(favorites_flags() | FORK_FLAG_BEAT);
        sf_clock_legacy = 0;
    }
}

/* The Music icon opens the web radio, unless the CD player was chosen or the online features are off. */
int
uis_radio(void) {
    return !(favorites_flags() & FORK_FLAG_CD_PLAYER) && sf_dcnow[0] != DCNOW_OFF;
}

int
uis_get(int row) {
    row = ROW(row);
    if (VALID(row) && rows[row].live) {
        return p2m_val[rows[row].live];
    }
    if (VALID(row) && rows[row].sysoff) {
        int v = SYS(row);
        return v < rows[row].count ? v : 0;
    }
    if (VALID(row) && rows[row].var == &beat_var) {
        return uis_beat();
    }
    if (VALID(row) && rows[row].var == &bg_var) {
        int v = (int)((favorites_flags() & FORK_BG_MASK) >> FORK_BG_SHIFT);
        return v < BG_PALETTE_COUNT ? v : 0;
    }
    if (VALID(row) && rows[row].var == &dark_var) {
        return (favorites_flags() & FORK_FLAG_DARK) != 0;
    }
    if (VALID(row) && rows[row].var == &jplogo_var) {
        return (favorites_flags() & FORK_FLAG_JP_LOGOS_EN) != 0;
    }
    if (VALID(row) && rows[row].var == &radio_var) {
        return uis_radio();
    }
    if (VALID(row) && rows[row].var == &saver_var) {
        int c = 0;
        while (c + 1 < rows[row].count && saver_minutes[c] < np_saver_minutes()) {
            c++;
        }
        return c;
    }
    return VALID(row) && rows[row].var ? (*rows[row].var)[0] : 0;
}

static void
set_row(int row, int choice) {
    if (VALID(row) && rows[row].live && choice >= 0 && choice < rows[row].count) {
        char v[32];
        p2m_text(rows[row].live, choice, v, sizeof(v));
        if (p2m_dev && p2m_set(p2m_dev, p2m_key(rows[row].live), v) == 0) {
            p2m_val[rows[row].live] = (uint8_t)choice;
            p2m_request(p2m_dev, "call sys.commit\n", v, sizeof(v)); /* the firmware keeps what is asked for */
        }
        return;
    }
    if (VALID(row) && rows[row].sysoff && choice >= 0 && choice < rows[row].count) {
        SYS(row) = (uint8_t)choice;
        sys_dirty = 1;
        if (rows[row].sysoff == 6) {
            sound_stereo(choice);
        }
        return;
    }
    if (VALID(row) && rows[row].var == &beat_var && choice >= 0 && choice < rows[row].count) {
        favorites_set_flags(choice ? favorites_flags() | FORK_FLAG_BEAT : favorites_flags() & ~(unsigned)FORK_FLAG_BEAT);
        return;
    }
    if (VALID(row) && rows[row].var == &bg_var && choice >= 0 && choice < rows[row].count) {
        favorites_set_flags((favorites_flags() & ~(unsigned)FORK_BG_MASK) | ((unsigned)choice << FORK_BG_SHIFT));
        return;
    }
    if (VALID(row) && rows[row].var == &dark_var && choice >= 0 && choice < rows[row].count) {
        favorites_set_flags(choice ? favorites_flags() | FORK_FLAG_DARK : favorites_flags() & ~(unsigned)FORK_FLAG_DARK);
        return;
    }
    if (VALID(row) && rows[row].var == &jplogo_var && choice >= 0 && choice < rows[row].count) {
        favorites_set_flags(choice ? favorites_flags() | FORK_FLAG_JP_LOGOS_EN : favorites_flags() & ~(unsigned)FORK_FLAG_JP_LOGOS_EN);
        return;
    }
    if (VALID(row) && rows[row].var == &saver_var && choice >= 0 && choice < rows[row].count) {
        np_set_saver_minutes(saver_minutes[choice]);
        return;
    }
    if (VALID(row) && rows[row].var == &radio_var && choice >= 0 && choice < rows[row].count) {
        favorites_set_flags(choice ? favorites_flags() & ~(unsigned)FORK_FLAG_CD_PLAYER : favorites_flags() | FORK_FLAG_CD_PLAYER);
        if (choice && sf_dcnow[0] == DCNOW_OFF) {
            sf_dcnow[0] = DCNOW_ON; /* it needs a connection: made by hand or by the radio, not at every start */
        }
        return;
    }
    if (VALID(row) && rows[row].var && choice >= 0 && choice < rows[row].count) {
        (*rows[row].var)[0] = (uint8_t)choice;
    }
}

void
uis_set(int row, int choice) {
    row = ROW(row);
    set_row(row, choice);
    if (VALID(row) && (rows[row].var == &sf_serial_vmu || rows[row].var == &sf_vm2_send_all)) {
        vmu_exclusive(rows[row].var);
        build_shown(); /* the rows that depend on them come and go */
    }
}

void
uis_background(uint32_t* top, uint32_t* bottom) {
    unsigned f = favorites_flags();
    bg_palette_apply((int)((f & FORK_BG_MASK) >> FORK_BG_SHIFT), (f & FORK_FLAG_DARK) != 0, top, bottom);
}

int
uis_dark(void) {
    return (favorites_flags() & FORK_FLAG_DARK) != 0;
}

uint32_t
uis_wave_tint(void) {
    unsigned f = favorites_flags();
    return bg_palette_wave_tint((int)((f & FORK_BG_MASK) >> FORK_BG_SHIFT), (f & FORK_FLAG_DARK) != 0);
}

const char*
uis_value(int shown_row) {
    int row = ROW(shown_row);
    static char date[24];
    if (VALID(row) && rows[row].action == UIS_ACTION_DATETIME) {
        int y, mo, d, h, mi;
        clock_get(&y, &mo, &d, &h, &mi);
        snprintf(date, sizeof(date), "%02d-%02d %02d:%02d", mo, d, h, mi); /* the year is in the editor */
        return date;
    }
    if (VALID(row) && rows[row].action == UIS_ACTION_VMUCLOCK) {
        return vmu_result;
    }
    if (VALID(row) && rows[row].action) {
        return "";
    }
    return uis_choice_name(shown_row, uis_get(shown_row));
}

int
uis_action(int row) {
    row = ROW(row);
    return VALID(row) ? rows[row].action : UIS_ACTION_NONE;
}

int
uis_icon(int row) {
    row = ROW(row);
    return VALID(row) ? rows[row].icon : -1;
}

int
uis_opens_popup(int row) {
    row = ROW(row);
    return VALID(row) && rows[row].count > 2;
}

void
uis_change(int row, int delta) {
    int r = ROW(row);
    if (!VALID(r) || !(rows[r].var || rows[r].sysoff || rows[r].live)) {
        return;
    }
    int v = (uis_get(row) + delta) % rows[r].count;
    if (v < 0) {
        v += rows[r].count;
    }
    uis_set(row, v);
}

void
uis_run(int row) {
    row = ROW(row);
    if (!VALID(row) || rows[row].action != UIS_ACTION_VMUCLOCK) {
        return;
    }
    /* as the BIOS's "Adjust the memory card(s) clock": every memory card gets the console's time */
    int found = 0, set = 0;
    time_t now = time(NULL);
    for (int i = 0; i < MAPLE_PORT_COUNT * MAPLE_UNIT_COUNT; i++) {
        maple_device_t* dev = maple_enum_type(i, MAPLE_FUNC_CLOCK);
        if (dev) {
            found++;
            set += vmu_set_datetime(dev, now) == MAPLE_EOK;
        }
    }
    if (!found) {
        snprintf(vmu_result, sizeof(vmu_result), "No memory card");
    } else {
        snprintf(vmu_result, sizeof(vmu_result), set == found ? "Done (%d)" : "Failed (%d/%d)", set, found);
    }
}

static uint32_t snapshot_hash;
static int snapshot_valid;

void
uis_snapshot(void) {
    snapshot_hash = savefile_content_hash();
    snapshot_valid = 1;
}

int
uis_commit(void) {
    if (snapshot_valid && !sys_dirty && savefile_content_hash() == snapshot_hash) {
        return 0; /* nothing changed since the screen was opened */
    }
    if (sys_dirty) {
        sys_dirty = 0;
        save_syscfg_settings();
    }
    if (savefile_save_home() < 0) {
        return -1;
    }
    uis_snapshot(); /* what is on the card now */
    return 0;
}

/* ---- Card defaults: the [BIOSMENU] section of DEFAULTS.INI on the menu disc ------------------------------------------
 * Derek's Card Manager copies its tools/openMenu/menu_data folder into the menu image and keeps DEFAULTS.INI sections
 * it does not know when it rewrites the file, so a stock Card Manager carries this section to the console. Each key is a
 * settings row's label in lower case with '_' between the words, each value one of its choices the same way, or the
 * choice's number (0 = first):
 *   [BIOSMENU]
 *   game_order=sd_card_order
 *   online_features=on_auto_connect
 *   recently_played=last_20
 * With "Card defaults" on (Settings > Other, the 1.7.1 Honor Menu Defaults byte) the keys that are there win at every
 * start; rows without a key keep what was saved, and what is changed on the console lasts until the next start. The
 * BIOS's own rows (language, sound, auto start: flash, not the save file) are not taken from the card. */
static void
cfg_norm(const char* in, char* out, size_t size) {
    size_t n = 0;
    int gap = 0;
    for (; *in && n + 1 < size; in++) {
        if ((*in == '+' || *in == '-') && isdigit((unsigned char)in[1])) { /* UTC+1 / UTC-1: a word of its own */
            const char* w = *in == '+' ? "plus" : "minus";
            if (n > 0 && n + 2 < size) {
                out[n++] = '_';
            }
            while (*w && n + 1 < size) {
                out[n++] = *w++;
            }
            gap = 1;
            continue;
        }
        if (isalnum((unsigned char)*in)) {
            if (gap && n > 0 && n + 2 < size) {
                out[n++] = '_';
            }
            out[n++] = (char)tolower((unsigned char)*in);
            gap = 0;
        } else {
            gap = 1;
        }
    }
    out[n] = '\0';
}

static int cfg_applied;
static int cfg_sd_warning;

static int
cfg_handler(void* user, const char* section, const char* name, const char* value) {
    (void)user;
    if (!strcasecmp(section, "MISC") && !strcasecmp(name, "serial_sd_warning")) { /* the Card Manager's "Warn when no serial SD card" */
        cfg_sd_warning = !strcmp(value, "1");
        return 1;
    }
    if (strcasecmp(section, "BIOSMENU") != 0 || sf_honor_defaults[0] != HONOR_DEFAULTS_ON) {
        return 1;
    }
    char key[48], want[48], have[48], line[96];
    cfg_norm(name, key, sizeof(key));
    cfg_norm(value, want, sizeof(want));
    for (int r = 0; r < NUM_ROWS; r++) {
        if (!rows[r].var || rows[r].sysoff || rows[r].var == &sf_honor_defaults || rows[r].var == &bg_var ||
            rows[r].var == &dark_var || rows[r].var == &jplogo_var || rows[r].var == &beat_var || rows[r].var == &saver_var) { /* those live in the favorites file, which is read after this */
            continue;
        }
        cfg_norm(rows[r].label, have, sizeof(have));
        if (strcmp(have, key) != 0) {
            continue;
        }
        int pick = -1;
        char* end;
        long n = strtol(value, &end, 10);
        if (end != value && *end == '\0' && n >= 0 && n < rows[r].count) {
            pick = (int)n;
        }
        for (int c = 0; pick < 0 && c < rows[r].count; c++) {
            cfg_norm(rows[r].names[c], have, sizeof(have));
            if (!strcmp(have, want)) {
                pick = c;
            }
        }
        if (pick < 0) {
            snprintf(line, sizeof(line), "bad value %.24s=%.40s", name, value);
            serial_log_block("cfg", line);
            return 1;
        }
        (*rows[r].var)[0] = (uint8_t)pick;
        cfg_applied++;
        return 1;
    }
    snprintf(line, sizeof(line), "unknown key %.40s", name);
    serial_log_block("cfg", line);
    return 1;
}

int
uis_apply_card_defaults(void) {
    cfg_applied = 0;
    if (ini_parse("/cd/DEFAULTS.INI", cfg_handler, NULL) == -1) {
        return 0; /* no file: nothing to do */
    }
    settings_sanitize();
    vmu_exclusive(NULL);
    char line[48];
    snprintf(line, sizeof(line), "%d settings from DEFAULTS.INI", cfg_applied);
    serial_log_block("cfg", line);
    return cfg_applied;
}

int
uis_sd_warning(void) {
    return cfg_sd_warning;
}
