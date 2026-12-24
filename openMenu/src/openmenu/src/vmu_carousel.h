/*
 * vmu_carousel: rendering primitives for the VMU art carousel.
 *
 * The gradient is a fixed backdrop; content (an icon, the swirl, or a stat card's
 * label + big 3D-digit number) is a separate layer that the runtime composites
 * on top and slides across, so only the content moves during a transition.
 *
 * Buffers are unpacked 32x48 (1 = lit/dark). These functions are pure (no KOS),
 * so they are host-testable; vmu_art.c owns the state machine.
 */
#pragma once
#include <stdint.h>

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

/* Unpack a packed 192-byte frame (icon/swirl content or cover) into a layer. */
void vmu_unpack(uint8_t out[VMU_PX_H][VMU_PX_W], const uint8_t frame[192]);

/* Pack an unpacked buffer into the native 192-byte LCD frame. */
void vmu_pack(uint8_t frame[192], const uint8_t pix[VMU_PX_H][VMU_PX_W]);
