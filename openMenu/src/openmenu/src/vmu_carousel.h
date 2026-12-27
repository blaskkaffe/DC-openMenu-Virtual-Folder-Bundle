/*
 * vmu_carousel: rendering primitives for the VMU art carousel.
 *
 * The gradient is a fixed backdrop; content (an icon or a stat card's
 * label + big 3D-digit number) is a separate layer that the runtime composites
 * on top and slides across, so only the content moves during a transition.
 *
 * Buffers are unpacked 32x48 (1 = lit/dark). No KOS in here, so it is
 * host-testable. The pictures drawn so far are kept in here: one thread only
 * (vmu_art.c's, which also owns the state machine).
 */
#pragma once
#include <stdint.h>

#include <bios_rom.h>

#define VMU_PX_W 48
#define VMU_PX_H 32

/* Fill pix with the fixed background gradient. */
void vmu_bg(uint8_t pix[VMU_PX_H][VMU_PX_W]);

/* Composite a content layer (bits + its cover/footprint, both unpacked) onto pix
 * (which already holds the gradient), shifted right by xoff. The content occludes
 * the gradient within its footprint and gets a 1px white halo. */
void vmu_place(uint8_t pix[VMU_PX_H][VMU_PX_W],
               const uint8_t bits[VMU_PX_H][VMU_PX_W],
               const uint8_t cov[VMU_PX_H][VMU_PX_W], int xoff);

/* Build a stat card's content layer: a label and `number` as big 3D outline
 * digits, into bits/cov (no gradient). `wag` picks the wag frame. */
void vmu_content_stat(uint8_t bits[VMU_PX_H][VMU_PX_W], uint8_t cov[VMU_PX_H][VMU_PX_W],
                      const char* label, const char* number, int wag);

/* Build an icon's content layer: a ROM model or one of bios_models.h, drawn the first time it is asked for (tens of milliseconds) and
 * kept. 0, or a model that cannot be drawn: empty, the backdrop alone. */
void vmu_content_model(uint8_t bits[VMU_PX_H][VMU_PX_W], uint8_t cov[VMU_PX_H][VMU_PX_W], int model, int wag);

/* Where the ROM's models are read from. */
void vmu_models_init(const bios_rom* rom);

/* Which part of the earth faces the viewer in the picture of BMODEL_GLOBE: the console's region byte, 0 Japan and Asia, 1 America, 2 Europe.
 * Before the first picture is drawn. */
void vmu_globe_region(int region);

/* Pack an unpacked buffer into the native 192-byte LCD frame. */
void vmu_pack(uint8_t frame[192], const uint8_t pix[VMU_PX_H][VMU_PX_W]);
