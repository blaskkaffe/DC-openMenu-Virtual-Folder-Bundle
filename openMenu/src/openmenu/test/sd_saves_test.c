/* sd_saves_test: saves on the serial SD card (sd_saves.c) with a folder as the card. Host build, from openMenu/src:
 *   gcc -std=gnu99 -Wall -Wextra -Iopenmenu/src openmenu/test/sd_saves_test.c -o sd_saves_test && ./sd_saves_test */
#define SDS_HOST_TEST
#define SDS_ROOT "/tmp/sds_test"
#include "sd_saves.c"

static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static uint8_t card[SDS_IMAGE_SIZE];

static void put16(uint8_t* p, int v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_file(const char* path, const void* d, size_t n) { FILE* f = fopen(path, "wb"); fwrite(d, 1, n, f); fclose(f); }

/* a formatted card with two files whose blocks are apart: PROTECTED (3 blocks) and a game (2) */
static void
make_card(void) {
    uint8_t *r = card + 255 * 512, *fat = card + 254 * 512, *dir = card + 253 * 512;
    memset(r, 0x55, 16);
    r[0x10] = 1, r[0x11] = 0x10, r[0x12] = 0x20, r[0x13] = 0x30, r[0x14] = 0xFF;
    put16(r + 0x46, 254), put16(r + 0x48, 1), put16(r + 0x4A, 253), put16(r + 0x4C, 13), put16(r + 0x4E, 7), put16(r + 0x50, 200);
    for (int i = 0; i < 256; i++) put16(fat + i * 2, 0xFFFC);
    const int chain[] = {199, 150, 12};
    for (int i = 0; i < 3; i++) {
        put16(fat + chain[i] * 2, i < 2 ? chain[i + 1] : 0xFFFA);
        memset(card + chain[i] * 512, 'a' + i, 512);
    }
    put16(fat + 0, 1), put16(fat + 2, 0xFFFA);
    memset(card, 'g', 512), memset(card + 512, 'h', 512);
    uint8_t* e = dir + 32; /* the first entry is free */
    e[0] = 0x33, e[1] = 0xFF, put16(e + 2, 199), memcpy(e + 4, "SAVE/ONE    ", 12), memcpy(e + 16, "\x20\x01\x03\x14\x12\x34\x56\x02", 8), put16(e + 0x18, 3);
    e = card + 252 * 512; /* the second block of the directory */
    e[0] = 0xCC, put16(e + 2, 0), memcpy(e + 4, "GAME_VMS    ", 12), put16(e + 0x18, 2), put16(e + 0x1A, 1);
}

int
main(void) {
    static vf_file f[VF_MAX_FILES];
    unsigned char* d;
    int n, shape, fr, total;
    unsigned colour;
    if (system("rm -rf /tmp/sds_test && mkdir -p /tmp/sds_test/A") != 0) return 1;
    make_card();
    put_file("/tmp/sds_test/CARD.VMU", card, sizeof(card));

    CHECK(sds_file_kind("SLOT1.VMU", 131072) == SDS_IMAGE && sds_file_kind("x.bin", 131072) == SDS_IMAGE && sds_file_kind("x.bin", 131073) == SDS_OTHER);
    CHECK(sds_file_kind("A.DCI", 32 + 512) == SDS_SAVE && sds_file_kind("A.DCI", 600) == SDS_OTHER && sds_file_kind("a.vmi", 108) == SDS_SAVE);
    CHECK(sds_file_kind("a.vms", 512) == SDS_PART && sds_file_kind("._A.VMI", 4096) == SDS_OTHER);

    CHECK(!sds_open() && sds_load() == -1);
    sds_choose("/tmp/sds_test/CARD.VMU", 1);
    CHECK(sds_open() && sds_is_image() && sds_load() == 0);
    sds_look(&shape, &colour, &fr, &total);
    CHECK(shape == 7 && colour == 0xFF302010u && fr == 195 && total == 200);
    CHECK((n = sds_list(f, VF_MAX_FILES)) == 2);
    CHECK(!strcmp(f[0].name, "SAVE/ONE    ") && f[0].blocks == 3 && f[0].protect && !f[0].is_game && f[0].time[1] == 1);
    CHECK(f[1].is_game && f[1].hdroff == 1 && f[1].blocks == 2);
    vf_file save = f[0], game = f[1];
    unsigned char *one, *two;
    int one_n, two_n;
    CHECK(sds_read(&save, &one, &one_n) == 0 && one_n == 1536 && one[0] == 'a' && one[512] == 'b' && one[1535] == 'c');
    CHECK(sds_read(&game, &two, &two_n) == 0 && two_n == 1024 && two[0] == 'g' && two[1023] == 'h');
    CHECK(sds_delete(&save) == -1); /* nothing is changed in an image */
    save.blocks = 4;
    CHECK(sds_read(&save, &d, &n) == -1); /* longer than its chain */
    save.blocks = 3;

    /* to the SD card: once, not again, another version beside it */
    one[1] = 1, one[2] = 2, one[3] = 3;
    CHECK(sds_store(&save, one, one_n) == 0);
    save.time[1] = 0x25;
    CHECK(sds_store(&save, one, one_n) == 1);
    one[700] = 'x';
    CHECK(sds_store(&save, one, one_n) == 0);
    CHECK(sds_store(&save, one, one_n) == 1);
    CHECK(sds_store(&game, two, two_n) == 0);
    struct stat st;
    CHECK(stat(SDS_SAVES "/SAVE_ONE.DCI", &st) == 0 && st.st_size == 32 + 1536 && stat(SDS_SAVES "/SAVE_ONE~2.DCI", &st) == 0 && stat(SDS_SAVES "/GAME_VMS.DCI", &st) == 0);
    uint8_t raw[40];
    CHECK(read_head(SDS_SAVES "/SAVE_ONE.DCI", raw, 40) == 40 && raw[0] == 0x33 && raw[1] == 0xFF && raw[32] == 3 && raw[35] == 'a'); /* words backwards */

    sds_choose(SDS_SAVES, 0);
    CHECK(!sds_is_image() && sds_load() == 0 && (n = sds_list(f, VF_MAX_FILES)) == 3);
    int changed = 0;
    for (int i = 0; i < n; i++) {
        CHECK(sds_read(&f[i], &d, &fr) == 0);
        if (f[i].is_game) CHECK(fr == 1024 && !memcmp(d, two, 1024) && f[i].hdroff == 1);
        else CHECK(fr == 1536 && f[i].protect && d[1] == 1 && !strcmp(f[i].name, "SAVE/ONE    "));
        changed += !f[i].is_game && d[700] == 'x';
        free(d);
    }
    CHECK(changed == 1);
    CHECK(sds_delete(&f[0]) == 0 && sds_delete(&f[0]) == -1 && sds_load() == 0 && sds_list(f, VF_MAX_FILES) == 2);

    /* .VMI + .VMS as from a website; the .VMS of the second one has the name the .VMI gives and is short */
    uint8_t v[108] = {0};
    memcpy(v + 80, "RESNAME", 7), memcpy(v + 88, "SONIC_VMS", 9), put16(v + 68, 2001), v[70] = 12, v[71] = 25, v[72] = 23, v[74] = 59, put16(v + 100, 1), put16(v + 104, 1000);
    put_file("/tmp/sds_test/A/sonic.vmi", v, 108);
    put_file("/tmp/sds_test/A/sonic.vms", card, 1000);
    put_file("/tmp/sds_test/A/OTHER.VMI", v, 108);
    put_file("/tmp/sds_test/A/RESNAME.VMS", card + 512, 600);
    put_file("/tmp/sds_test/A/broken.DCI", v, 100);
    sds_choose("/tmp/sds_test/A", 0);
    CHECK(sds_load() == 0 && (n = sds_list(f, VF_MAX_FILES)) == 2);
    for (int i = 0; i < n; i++) {
        CHECK(!strcmp(f[i].name, "SONIC_VMS   ") && f[i].blocks == 2 && f[i].protect && f[i].time[0] == 0x20 && f[i].time[1] == 1 && f[i].time[2] == 0x12 && f[i].time[3] == 0x25);
        CHECK(sds_read(&f[i], &d, &fr) == 0 && fr == 1024 && (d[0] == 'g' || d[0] == 'h') && d[1001] == 0);
        free(d);
    }
    CHECK(sds_delete(&f[0]) == 0 && sds_delete(&f[1]) == 0);

    /* not a card's image, and one with a root block that points outside */
    put16(card + 255 * 512 + 0x4A, 300);
    put_file("/tmp/sds_test/CARD.VMU", card, sizeof(card));
    sds_choose("/tmp/sds_test/CARD.VMU", 1);
    CHECK(sds_load() == -1 && sds_list(f, VF_MAX_FILES) == 0);
    /* a chain that runs in a circle stays inside the file's length; random bytes never read outside (run with -fsanitize=address) */
    srand(1);
    for (int k = 0; k < 3000; k++) {
        make_card();
        for (int i = 0; i < 40; i++) card[(rand() % 3 + 252) * 512 + rand() % 512 + (rand() % 4 == 0 ? 512 : 0)] = (uint8_t)rand();
        put_file("/tmp/sds_test/CARD.VMU", card, sizeof(card));
        if (sds_load() == 0) {
            n = sds_list(f, VF_MAX_FILES);
            for (int i = 0; i < n; i++) if (sds_read(&f[i], &d, &fr) == 0) free(d);
            sds_look(&shape, &colour, &fr, &total);
        }
    }
    sds_close();
    printf("%d checks, %d failed\n", checks, bad);
    free(one), free(two);
    return bad != 0;
}
