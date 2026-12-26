/*
 * serial_speed: the speeds of the rear serial port and which one a connection uses. Pure logic (no KOS), host-tested with
 * test/serial_speed_test.c; dcnow_net.c does the trying.
 *
 * The port makes 1562500 / n baud. A DreamPi with a USB cable stays at 115200. A DC-PicoLink follows whatever the Dreamcast sends, up to
 * 1562500, the port's top. In dccheck's runs, with KallistiOS's receiver, one packet in seven to the Dreamcast was lost there: Auto takes a
 * speed only after a stream came back whole (serial_port_stream_test), and goes a step slower when bytes go bad later.
 */
#pragma once

enum { SS_AUTO, SS_57600, SS_115200, SS_230400, SS_390625, SS_520833, SS_781250, SS_1562500, SS_COUNT };

const char* ss_name(int speed); /* "Auto", "115200" ... */
int ss_baud(int speed);         /* what is asked for; 0 for Auto */
/* n - 1 for the port's rate register: the nearest rate there is. (KOS and dcload round down, which makes 120192 of 115200: 4.3 % too fast for
 * an exact 115200 at the other end. This gives 111607, 3.1 % too slow.) */
int ss_divider(int baud);
int ss_slower(int speed); /* the next one down that Auto uses, not under 115200 */

/* The speed for a connection, 0 when nothing answers. `tried` sets the port to a speed and says whether the other end works at it.
 * A chosen speed is the only one tried. Auto starts at 115200, which every other end knows; then the one that was `found` last time. When there
 * is none, or it does not work any more, the fastest that works is looked for; an other end that does not come along to 230400 stays at
 * 115200. The port is left at the speed returned. */
int ss_pick(int setting, int found, int (*tried)(int speed, void* user), void* user);
