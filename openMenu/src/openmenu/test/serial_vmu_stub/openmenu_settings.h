/* What serial_vmu.c uses of the settings, for the host test. */
#pragma once
#include <stdint.h>
enum { SERIAL_VMU_OFF = 0, SERIAL_VMU_A1 };
enum { SERIAL_VMU_MULTISLOT_OFF = 0, SERIAL_VMU_MULTISLOT_ON };
extern uint8_t* sf_serial_vmu;
extern uint8_t* sf_serial_vmu_multislot;
