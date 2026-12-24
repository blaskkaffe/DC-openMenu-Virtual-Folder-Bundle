/*
 * globe: the Internet screen's earth: 320 flat faces in the BIOS's style, and where the players are on it. The data is made by
 * openMenu/tools/gen_globe.py. Portable but for the picture, which gfx.c keeps.
 */
#pragma once

#include <bios_scene.h>

/* The ball at cx, cy with radius r, the place lat, lon (degrees) towards the eye; `z` its depth (1/w), `light` 1 as it is, less: darker. */
void globe_draw(const bscene_sink* sink, float cx, float cy, float r, float lat, float lon, float z, float light);
/* Where the place lat, lon is on the ball drawn like that. Returns how far it is turned to the eye: 1 in the middle, 0 at the rim, less: behind. */
float globe_point(float cx, float cy, float r, float to_lat, float to_lon, float lat, float lon, float* x, float* y);
/* A light on it: soft, `size` pixels wide on each side, with a core. */
void globe_light(const bscene_sink* sink, float x, float y, float size, float z, uint32_t argb, uint32_t core);

/* Places: 1 when known. A time zone's own city ("Europe/Stockholm"), the middle of a country ("SE"; its name in *name). */
int globe_zone(const char* zone, float* lat, float* lon);
int globe_country(const char* code, float* lat, float* lon, const char** name);
/* Somewhere on land, always the same place for the same text. */
void globe_somewhere(const char* text, float* lat, float* lon);
