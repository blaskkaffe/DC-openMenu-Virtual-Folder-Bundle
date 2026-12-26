/* serial_speed: see serial_speed.h. */
#include "serial_speed.h"

static const struct {
    const char* name;
    int baud;
} speeds[SS_COUNT] = {
    {"Auto", 0}, {"57600", 57600}, {"115200", 115200}, {"230400", 230400}, {"390625", 390625}, {"520833", 520833}, {"781250", 781250}, {"1562500", 1562500},
};

const char*
ss_name(int speed) {
    return speed >= 0 && speed < SS_COUNT ? speeds[speed].name : "";
}

int
ss_baud(int speed) {
    return speed >= 0 && speed < SS_COUNT ? speeds[speed].baud : 0;
}

int
ss_divider(int baud) {
    if (baud < 6104) {
        return 255;
    }
    const int n = 1562500 / baud; /* this one is too fast or right, the next too slow */
    if (n < 1) {
        return 0;
    }
    const double fast = 1562500.0 / n / baud - 1.0, slow = 1.0 - 1562500.0 / (n + 1) / baud;
    return fast <= slow ? n - 1 : n;
}

int
ss_slower(int speed) {
    return speed > SS_781250 ? SS_781250 : speed > SS_115200 ? speed - 1 : SS_115200;
}

int
ss_pick(int setting, int found, int (*tried)(int speed, void* user), void* user) {
    if (setting > SS_AUTO && setting < SS_COUNT) {
        return tried(setting, user) ? setting : 0;
    }
    if (!tried(SS_115200, user)) {
        return 0;
    }
    if (found == SS_115200) {
        return found;
    }
    if (found > SS_115200 && found <= SS_781250 && tried(found, user)) {
        return found;
    }
    if (tried(SS_230400, user)) {
        for (int s = SS_781250; s > SS_230400; s--) {
            if (s != found && tried(s, user)) {
                return s;
            }
        }
        if (tried(SS_230400, user)) {
            return SS_230400;
        }
    }
    return tried(SS_115200, user) ? SS_115200 : 0;
}
