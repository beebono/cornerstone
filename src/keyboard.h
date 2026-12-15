/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_KEYBOARD_H
#define CORNERSTONE_KEYBOARD_H

#include "ui.h"

#define KEYBOARD_MAX_KEYS 40

enum keyboard_result { KEYBOARD_NONE, KEYBOARD_REDRAW, KEYBOARD_TEXT, KEYBOARD_BACKSPACE, KEYBOARD_ENTER };

struct keyboard_key {
	struct ui_button button;
	int kind;
	char text[2];
};

/* A touch keyboard drawn inside Cornerstone, so typing never needs window focus.
 * Only the labels of the layer being shown are held as textures. */
struct keyboard {
	SDL_Renderer *r;
	TTF_Font *font;
	SDL_Rect area;
	struct keyboard_key keys[KEYBOARD_MAX_KEYS];
	int count;
	int layer;
	int pressed;
};

void keyboard_open(struct keyboard *k, SDL_Renderer *r, TTF_Font *font, const SDL_Rect *area);
/* For KEYBOARD_TEXT, *text is the string to insert. Every result but NONE needs a redraw. */
enum keyboard_result keyboard_event(struct keyboard *k, const SDL_Event *ev, const char **text);
void keyboard_draw(const struct keyboard *k);
void keyboard_close(struct keyboard *k);

#endif
