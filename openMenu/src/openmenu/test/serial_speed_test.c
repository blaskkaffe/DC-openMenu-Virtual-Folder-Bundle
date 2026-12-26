/* serial_speed_test: which serial speed a connection ends up with, against other ends of every kind.
 *   gcc -Wall -o serial_speed_test openmenu/test/serial_speed_test.c openmenu/src/backend/serial_speed.c -Iopenmenu/src/backend && ./serial_speed_test */
#include <stdio.h>
#include "serial_speed.h"

static int bad, works, asked, last;
#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static int end(int s, void* u) { (void)u; asked++; last = s; return works >> s & 1; }
static int pick(int setting, int found, int speeds) { works = speeds; asked = 0; last = -1; return ss_pick(setting, found, end, 0); }
#define UPTO(s) ((2 << (s)) - 2)

int main(void) {
    const int pi = 1 << SS_115200, all = UPTO(SS_1562500);
    /* nothing there: one question, whatever was found before */
    CHECK(pick(SS_AUTO, 0, 0) == 0 && asked == 1);
    CHECK(pick(SS_AUTO, SS_781250, 0) == 0 && asked == 1);
    /* a DreamPi: one step up the first time, back again, none later */
    CHECK(pick(SS_AUTO, 0, pi) == SS_115200 && asked == 3 && last == SS_115200);
    CHECK(pick(SS_AUTO, SS_115200, pi) == SS_115200 && asked == 1);
    /* a cable that follows: the fastest there is; later straight to it */
    CHECK(pick(SS_AUTO, 0, all) == SS_1562500 && last == SS_1562500 && asked == 3);
    CHECK(pick(SS_AUTO, 0, UPTO(SS_781250)) == SS_781250 && last == SS_781250);
    CHECK(pick(SS_AUTO, SS_781250, all) == SS_781250 && asked == 2);
    CHECK(pick(SS_AUTO, SS_390625, all) == SS_390625 && asked == 2);
    /* the fast ones do not work any more */
    CHECK(pick(SS_AUTO, SS_781250, UPTO(SS_520833)) == SS_520833 && last == SS_520833);
    CHECK(pick(SS_AUTO, 0, UPTO(SS_230400)) == SS_230400 && last == SS_230400);
    CHECK(pick(SS_AUTO, SS_781250, pi) == SS_115200 && last == SS_115200);
    CHECK(pick(SS_AUTO, SS_1562500, all) == SS_1562500 && asked == 2);
    CHECK(pick(SS_AUTO, SS_1562500, UPTO(SS_781250)) == SS_781250);
    /* a choice is a choice */
    for (int s = 1; s < SS_COUNT; s++) {
        CHECK(pick(s, SS_115200, all) == s && asked == 1);
        CHECK(pick(s, SS_781250, all & ~(1 << s)) == 0 && asked == 1);
        const double real = 1562500.0 / (ss_divider(ss_baud(s)) + 1), off = real / ss_baud(s) - 1.0;
        CHECK(off < 0.005 && off > -0.032 && ss_name(s)[0]);
        CHECK(ss_slower(s) >= SS_115200 && ss_slower(s) <= SS_781250 && ss_slower(SS_1562500) == SS_781250 && (s <= SS_115200 || ss_slower(s) < s));
    }
    CHECK(ss_divider(115200) == 13 && ss_divider(781250) == 1 && ss_divider(1562500) == 0 && ss_divider(3000000) == 0 && ss_divider(300) == 255);
    printf(bad ? "%d failed\n" : "serial_speed ok\n", bad);
    return bad != 0;
}
