/*
 * ui_buttons: what the controller's buttons do, as flat ovals in the buttons' own colours (A red, B blue, X yellow, Y green) with the word
 * beside them, like the buttons of the BIOS's File screen.
 */
#pragma once

#include <stdint.h>

/* The oval of button `which` ('A', 'B', 'X' or 'Y') with its middle at cx, cy, drawn at the depth z (1/w). */
void ub_oval(char which, float cx, float cy, float z);
/* One button: `word` starts at x, its oval sticks out UB_LEFT to the left of it. */
#define UB_LEFT 27.0f
void ub_button(char which, const char* word, float x, float y, float z);
/* A line such as "Up/Down: scroll  A: Open  B: Back": every part (two blanks between them) that starts with a button's letter becomes an
 * oval and its word, the others stay text in `ink`. */
float ub_line_width(const char* text);
void ub_line(const char* text, float x, float y, float z, uint32_t ink);
/* The button of the line at pixel px, 0 for none. The line as last drawn with ub_line(). */
char ub_line_at(float px, float py);
/* no line on this frame (yet) */
void ub_line_forget(void);
