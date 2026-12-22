/* serial_vmu_test: the Serial VMU flows of openMenu 1.7.3 against a fake VMU and a folder as the SD card. Host build, from openMenu/src:
 *   gcc -std=gnu99 -Wall -Wextra -Iopenmenu/test/serial_vmu_stub -Iopenmenu/src -Iopenmenu_shared/include \
 *       openmenu/test/serial_vmu_test.c -o serial_vmu_test && ./serial_vmu_test */
#define SVMU_HOST_TEST
#define SVMU_SD "/tmp/svmu_test"
#define SVMU_EMPTY_VMU "/tmp/svmu_test/EMPTY.VMU"
#include "serial_vmu.c"

static uint8_t serial_vmu[1], multislot[1];
uint8_t* sf_serial_vmu = serial_vmu;
uint8_t* sf_serial_vmu_multislot = multislot;

static uint8_t vmu[8][TOTAL_SIZE];
static int plugged[8], sd_there, fail_at = -1, lcd[8], retries;
static gd_item game;

int vmu_read_block(int d, int b, uint8_t* out) {
    if (!plugged[d] || b == fail_at) return -1;
    memcpy(out, vmu[d] + b * 512, 512);
    return 0;
}
int vmu_write_block(int d, int b, const uint8_t* in) {
    if (!plugged[d] || b == fail_at) return -1;
    memcpy(vmu[d] + b * 512, in, 512);
    return 0;
}
int vmu_present(int d) { return plugged[d]; }
const char* vmu_type(int d) { return d == 3 ? "VMUPro" : "VMU"; }
void vmu_lcd(int d, int busy) { lcd[d] = busy; }
void retry_sd(void) { retries++; }
bool savefile_sd_available(void) { return sd_there; }
const gd_item* list_find_by_product(const char* p) { return strcmp(p, game.product) ? NULL : &game; }

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #c); dump(); } } while (0)
static void dump(void) {
    for (int i = 0, r; i < svmu_line_count(); i++) { const char* t = svmu_line(i, &r); printf("   %2d %c %s\n", r, r >= 0 && r == svmu_row() ? '>' : ' ', t); }
}
static int shows(const char* text) {
    for (int i = 0, r; i < svmu_line_count(); i++) if (!strcmp(svmu_line(i, &r), text)) return 1;
    return 0;
}
static void run(void) { for (int i = 0; i < 400 && svmu_phase_get() == SVMU_BUSY; i++) svmu_step(); }
/* the row with this text, chosen by moving the cursor there */
static void pick(const char* text) {
    for (int i = 0, r; i < svmu_line_count(); i++) {
        if (!strcmp(svmu_line(i, &r), text) && r >= 0) {
            for (int n = 0; n < 30 && svmu_row() != r; n++) svmu_move(1);
            CHECK(svmu_row() == r);
            svmu_accept();
            return;
        }
    }
    bad++; printf("FAIL no row \"%s\"\n", text); dump();
}
static void put(const char* path, const void* data, size_t n) { FILE* f = fopen(path, "wb"); fwrite(data, 1, n, f); fclose(f); }
static int get(const char* path, char* out, size_t n) { FILE* f = fopen(path, "rb"); if (!f) return -1; int k = (int)fread(out, 1, n - 1, f); out[k] = 0; fclose(f); return k; }
static void reset(int slots) {
    static uint8_t empty[TOTAL_SIZE];
    svmu_finish();
    (void)!system("rm -rf /tmp/svmu_test && mkdir -p /tmp/svmu_test/OPENMENU/SAVES/T-1234N");
    memset(empty, 0xEE, sizeof(empty));
    put(SVMU_EMPTY_VMU, empty, sizeof(empty));
    memset(plugged, 0, sizeof(plugged)); memset(vmu, 0x11, sizeof(vmu));
    plugged[0] = 1; sd_there = 1; fail_at = -1;
    serial_vmu[0] = SERIAL_VMU_A1; multislot[0] = slots ? SERIAL_VMU_MULTISLOT_ON : 0;
    memset(&game, 0, sizeof(game));
    strcpy(game.product, "T-1234N"); strcpy(game.name, "A GAME WITH A NAME THAT IS FAR TOO LONG FOR IT"); strcpy(game.type, "game");
}
static uint8_t img[TOTAL_SIZE];
#define SAVES "/tmp/svmu_test/OPENMENU/SAVES/T-1234N/"
#define LAST "/tmp/svmu_test/OPENMENU/LASTDISC.TXT"

int main(void) {
    char t[256];
    memset(img, 0x55, sizeof(img));

    /* first time: format, launch, then the backup at the next start */
    reset(0);
    CHECK(svmu_applies(&game));
    svmu_begin_restore(&game, SVMU_GO_GAME);
    CHECK(svmu_phase_get() == SVMU_ASK && shows("No existing Serial VMU found.") && shows("Launch with VMU as is"));
    CHECK(shows("T-1234N - A GAME WITH A NAME THAT IS FAR T..."));
    pick("Start fresh and format VMU");
    CHECK(shows("Format VMU in Port A Socket 1?") && shows("All data on this VMU will be lost."));
    pick("No");
    CHECK(shows("No existing Serial VMU found.") && s.rows == 4);
    pick("Start fresh and format VMU");
    svmu_back();
    CHECK(shows("No existing Serial VMU found."));
    pick("Start fresh and format VMU");
    pick("Yes");
    CHECK(svmu_phase_get() == SVMU_BUSY && shows("Formatting VMU...") && lcd[0] == 1);
    CHECK(svmu_row() == -1);
    run();
    CHECK(svmu_phase_get() == SVMU_LAUNCH && svmu_action_get() == SVMU_GO_GAME && lcd[0] == 0 && vmu[0][5] == 0xEE);
    CHECK(get(LAST, t, sizeof(t)) > 0 && !strcmp(t, "T-1234N-1"));
    CHECK(get(SAVES "TITLE.TXT", t, sizeof(t)) > 0 && !strcmp(t, game.name));
    svmu_finish();
    memset(vmu[0], 0x42, TOTAL_SIZE);
    CHECK(svmu_begin_backup() == 1 && shows("Backing up Serial VMU...") && shows("Block 0 / 256 (0 KB)"));
    svmu_step(); svmu_step(); svmu_step();
    CHECK(shows("Block 2 / 256 (1 KB)"));
    run();
    CHECK(svmu_phase_get() == SVMU_CLOSE && access(LAST, F_OK) != 0);
    CHECK(get(SAVES "SLOT1.VMU", (char*)img, sizeof(img)) > 0 && img[9] == 0x42);
    svmu_finish();
    CHECK(svmu_begin_backup() == 0);

    /* restore, a pending note of another game does not ask anything (1.7.3 does not either) */
    memset(img, 0x55, sizeof(img)); put(SAVES "SLOT1.VMU", img, sizeof(img)); put(LAST, "HDR-0000-2", 10);
    svmu_begin_restore(&game, SVMU_GO_EXIT);
    CHECK(shows("Restoring Serial VMU..."));
    run();
    CHECK(svmu_phase_get() == SVMU_LAUNCH && svmu_action_get() == SVMU_GO_EXIT && vmu[0][TOTAL_SIZE - 1] == 0x55);
    CHECK(get(LAST, t, sizeof(t)) > 0 && !strcmp(t, "T-1234N-1"));

    /* a block fails */
    reset(0); put(SAVES "SLOT1.VMU", img, sizeof(img)); fail_at = 7;
    svmu_begin_restore(&game, SVMU_GO_EXIT); run();
    CHECK(shows("Failed to restore save at block 7.") && shows("Exit with VMU as is (back up on return)") && s.rows == 4 && lcd[0] == 0);
    fail_at = -1; pick("Retry"); run();
    CHECK(svmu_phase_get() == SVMU_LAUNCH);
    svmu_finish(); fail_at = 200; svmu_begin_backup(); run();
    CHECK(shows("Failed to backup save at block 200.") && s.rows == 3);
    pick("Skip for now (ask again on next boot)");
    CHECK(svmu_phase_get() == SVMU_CLOSE && access(LAST, F_OK) == 0);
    svmu_finish(); svmu_begin_backup(); run(); pick("Skip entirely");
    CHECK(svmu_phase_get() == SVMU_CLOSE && access(LAST, F_OK) != 0);

    /* a file of the wrong size */
    reset(0); put(SAVES "SLOT1.VMU", img, 1000);
    svmu_begin_restore(&game, SVMU_GO_GAME);
    CHECK(shows("Serial VMU is corrupted.") && shows("Expected 131072 bytes, found 1000.") && s.rows == 3);
    pick("Start fresh and format VMU"); pick("No");
    CHECK(shows("Serial VMU is corrupted."));
    unlink(SVMU_EMPTY_VMU); pick("Start fresh and format VMU"); pick("Yes");
    CHECK(shows("Format VMU in Port A Socket 1?")); /* no EMPTY.VMU: stays */
    svmu_back(); pick("Launch with VMU as is");
    CHECK(svmu_phase_get() == SVMU_LAUNCH && access(LAST, F_OK) == 0);

    /* no SD card */
    reset(0); sd_there = 0;
    svmu_begin_restore(&game, SVMU_GO_CHEATS);
    CHECK(shows("Serial SD adapter not detected.") && s.rows == 3);
    pick("Retry detection"); CHECK(retries == 1 && shows("Serial SD adapter not detected."));
    pick("Launch without Serial VMU");
    CHECK(svmu_phase_get() == SVMU_LAUNCH && svmu_action_get() == SVMU_GO_CHEATS);
    CHECK(access(LAST, F_OK) != 0);

    /* the device picker */
    reset(0); plugged[0] = 0; put(SAVES "SLOT1.VMU", img, sizeof(img));
    svmu_begin_restore(&game, SVMU_GO_GAME);
    CHECK(shows("No VMU in Port A Socket 1.") && s.rows == 3 && svmu_row() == 1);
    svmu_move(-1); CHECK(svmu_row() == 2); /* "Use selected" is passed over */
    plugged[3] = 1; svmu_step();
    CHECK(shows("           Socket 2: VMUPro") && svmu_row() == 0);
    plugged[4] = 1; svmu_step(); CHECK(svmu_row() == 1 && shows("Port C - Socket 1: VMU"));
    plugged[4] = 0; svmu_step(); CHECK(svmu_row() == 0);
    svmu_accept(); CHECK(svmu_row() == 1 && shows("           Socket 2: VMUPro <"));
    svmu_accept(); run();
    CHECK(svmu_phase_get() == SVMU_LAUNCH && vmu[3][3] == 0x55 && vmu[0][3] == 0x11);
    svmu_finish(); plugged[3] = 0; svmu_begin_backup();
    CHECK(shows("Select a VMU for this backup.") && shows("Skip entirely"));
    pick("Skip entirely"); CHECK(access(LAST, F_OK) != 0);

    /* the slots: straight to slot 1 while all are empty, else asked, for the backup too with the cursor on the slot that was used */
    reset(1);
    svmu_begin_restore(&game, SVMU_GO_GAME); CHECK(shows("No existing Serial VMU found."));
    put(SAVES "SLOT3.VMU", img, sizeof(img)); put(SAVES "SLOT3.TXT", "  A label that is longer than twenty eight\r\n", 44);
    svmu_begin_restore(&game, SVMU_GO_GAME);
    CHECK(shows("Select a Serial VMU slot to restore.") && shows("Slot 1 (EMPTY)") && shows("A label that is longer th..."));
    CHECK(s.rows == 7);
    svmu_move(-1); CHECK(svmu_row() == 6); svmu_move(1); CHECK(svmu_row() == 0);
    CHECK(svmu_set_row(2)); svmu_accept(); run();
    CHECK(svmu_phase_get() == SVMU_LAUNCH && get(LAST, t, sizeof(t)) > 0 && !strcmp(t, "T-1234N-3"));
    svmu_finish(); memset(vmu[0], 0x77, TOTAL_SIZE); svmu_begin_backup();
    CHECK(shows("Select a Serial VMU slot for backup.") && svmu_row() == 2);
    svmu_accept(); run();
    CHECK(svmu_phase_get() == SVMU_CLOSE && get(SAVES "SLOT3.VMU", (char*)img, sizeof(img)) > 0 && img[1] == 0x77);

    /* no line is wider than the window's font line */
    for (int st = ST_NO_SD; st <= ST_LOAD_FAILED; st++) {
        for (int k = 0; k < 4; k++) {
            s.is_backup = k & 1; s.action = k & 2 ? SVMU_GO_EXIT : SVMU_GO_GAME; s.error_block = 255; s.file_size = 99999999;
            go(st);
            CHECK(s.lines > 0 && s.lines < MAX_LINES && s.rows >= 2);
        }
    }
    svmu_finish();
    printf(bad ? "%d of %d failed\n" : "serial VMU ok (%d checks)\n", bad ? bad : checks, checks);
    return bad != 0;
}
