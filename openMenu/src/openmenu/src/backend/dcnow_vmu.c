/*
 * File: dcnow_vmu.c
 * Project: openmenu
 * Dreamcast Now! on the VMU LCD: the player counts for vmu_art.c's cards.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arch/timer.h>
#include <crayon_savefile/peripheral.h>
#include <openmenu_savefile.h>
#include <openmenu_settings.h>

#include "backend/dcnow_fetch.h"
#include "backend/dcnow_net.h"
#include "backend/dcnow_vmu.h"

#define GAMES_MAX    32

typedef struct game_row {
    char code[16];
    int count;
} game_row_t;

static bool screen_active = false;

/* The games with players, most first, rebuilt on every new fetch generation. */
static game_row_t games[GAMES_MAX];
static int game_count = 0;
static int online_total = 0;
static int list_generation = -1;
static bool list_valid = false; /* The fetch store holds a list. */

static uint64_t last_fetch_started = 0;

static int
by_count_then_code(const void* a, const void* b) {
    const game_row_t* l = a;
    const game_row_t* r = b;

    if (l->count != r->count) {
        return r->count - l->count;
    }
    return strcmp(l->code, r->code);
}

/* Groups the newest player list by game. Players without a game only count in the total. */
static void
take_games(const dcnow_fetch_status_t* fetch) {
    static dcnow_player_t players[DCNOW_PLAYER_MAX];
    int count = dcnow_fetch_copy(players, DCNOW_PLAYER_MAX);

    game_count = 0;
    for (int i = 0; i < count; i++) {
        int g;
        if (players[i].code[0] == '\0') {
            continue;
        }
        for (g = 0; g < game_count; g++) {
            if (strcmp(games[g].code, players[i].code) == 0) {
                break;
            }
        }
        if (g == game_count) {
            if (game_count == GAMES_MAX) {
                continue;
            }
            snprintf(games[g].code, sizeof(games[g].code), "%s", players[i].code);
            games[g].count = 0;
            game_count++;
        }
        games[g].count++;
    }
    qsort(games, (size_t)game_count, sizeof(games[0]), by_count_then_code);
    online_total = fetch->online_total;
    list_generation = fetch->generation;
    list_valid = fetch->list_valid;
}

static bool
screen_wanted(void) {
    return sf_dcnow[0] != DCNOW_OFF && sf_dcnow_refresh[0] != DCNOW_REFRESH_OFF && sf_dcnow_vmu[0] == DCNOW_VMU_ON;
}

void
dcnow_vmu_tick(void) {
    dcnow_status_t status;
    dcnow_fetch_status_t fetch;

    dcnow_conn_poll(&status);

    /* vmu_art shows the counts as cards; this only keeps the data up to date. */
    if (!screen_wanted()) {
        screen_active = false;
        return;
    }

    dcnow_fetch_poll(&fetch);
    if (fetch.generation != list_generation) {
        take_games(&fetch);
    }
    screen_active = status.state == DCNOW_CONN_ONLINE && list_valid; /* no cards of zeroes before the first list */

    /* Auto-Refresh belongs to the tick while the screen is on. A fetch started
     * elsewhere, such as the window's Refresh, restarts the interval too. */
    if (fetch.state == DCNOW_FETCH_RUNNING) {
        last_fetch_started = timer_ms_gettime64();
    }
    if (status.state == DCNOW_CONN_ONLINE && fetch.state != DCNOW_FETCH_RUNNING
        && timer_ms_gettime64() - last_fetch_started >= (uint64_t)dcnow_refresh_seconds(sf_dcnow_refresh[0]) * 1000) {
        last_fetch_started = timer_ms_gettime64();
        dcnow_fetch_start();
    }
}

bool
dcnow_vmu_screen_active(void) {
    return screen_active;
}

int
dcnow_vmu_online_total(void) {
    return online_total;
}

int
dcnow_vmu_game_count(void) {
    return game_count;
}

int
dcnow_vmu_game(int i, char* code, int cap) {
    if (i < 0 || i >= game_count) {
        return -1;
    }
    snprintf(code, (size_t)cap, "%s", games[i].code);
    return games[i].count;
}

void
dcnow_vmu_release(void) {
    screen_active = false;
}
