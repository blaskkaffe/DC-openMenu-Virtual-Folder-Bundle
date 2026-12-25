/*
 * sd_saves: memory card saves on the serial SD card (a plain SD adapter or a DC-PicoLink / Project Atlantis cable), shown by the File
 * screen as if they were a memory card. Two kinds of thing can be opened:
 *   - an image of a whole card (131072 bytes, .VMU or .BIN): the Serial VMU's SLOTn.VMU and the images of other tools. Read only.
 *   - a folder with single saves: .DCI, or .VMI with its .VMS.
 * What is copied from a memory card goes to /sd/OPENMENU/VMU as a .DCI: one file with the save's name, date and flags in it, which the
 * cable's web page and the PC tools read. Nothing is ever written over there: the same save again is left as it is, another version gets
 * the next free name (NAME~2.DCI).
 *
 * One card is open at a time and the calls must not overlap (the File screen's reader thread and its commands take turns). Portable C,
 * host-tested (test/sd_saves_test.c).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef SDS_TEST
#include <openmenu_savefile.h>
#endif
#include "vmu_files.h"

#ifndef SDS_ROOT
#define SDS_ROOT "/sd"
#endif
#ifndef SDS_SAVES
#define SDS_SAVES SDS_ROOT "/OPENMENU/VMU" /* the saves copied here from memory cards */
#endif
#ifdef SDS_TEST /* CMake OM_SD_TEST: the emulator has no serial SD card */
#define savefile_sd_available() 1
#endif
#define SDS_IMAGE_SIZE (256 * 512)
#define SDS_PATH 256

/* What a file is by its name and size. */
enum { SDS_OTHER, SDS_IMAGE, SDS_SAVE, SDS_PART /* a .VMS: belongs to its .VMI */ };
int sds_file_kind(const char* name, long size);

/* Says what to open; the next sds_load() (on the reader thread) reads it. */
void sds_choose(const char* path, int image);
void sds_close(void);
int sds_is_image(void);
int sds_open(void); /* something is chosen */
/* Reads the image or the folder. 0, or -1 when it cannot be read or is not the image of a formatted card. */
int sds_load(void);
/* The saves, in the order of the card or folder. Returns how many. vf_file.firstblk tells two of one name apart. */
int sds_list(vf_file* out, int max);
/* An image: its icon shape, colour (0xAARRGGBB, 0xFFFFFFFF none) and blocks. */
void sds_look(int* shape, unsigned int* colour, int* free_blocks, int* total_blocks);
/* A save's data as it is on a card; *data is malloc'd. 0 or -1. */
int sds_read(const vf_file* f, unsigned char** data, int* size);
/* Puts a save into SDS_SAVES. 0 written, 1 it was there already, -1 failed. */
int sds_store(const vf_file* f, const unsigned char* data, int size);
/* Deletes a single save (not in an image). 0 or -1. */
int sds_delete(const vf_file* f);
/* An SD card, 32x32, a bit a pixel (as the card icons of the BIOS): for the display of the card that stands for a folder. */
const uint8_t* sds_picture(void);
