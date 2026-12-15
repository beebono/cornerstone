/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "keyboard.h"

#include <string.h>

enum { LAYER_LOWER, LAYER_UPPER, LAYER_SYMBOLS, LAYER_COUNT };
enum { KIND_CHAR, KIND_SHIFT, KIND_LAYER, KIND_BACKSPACE, KIND_ENTER };

#define ROWS 4
/* Key widths are counted in half keys; every row is 20 wide. */
#define ROW_UNITS 20

static const char *const letters[LAYER_COUNT][3] = {
	{ "qwertyuiop", "asdfghjkl", "zxcvbnm" },
	{ "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM" },
	{ "1234567890", "-/:;()&@\"", "'?!+=*#" },
};

static void add_key(struct keyboard *k, int row, int *unit, int units, int kind, const char *label, char ch)
{
	int gap = k->area.h / 60;
	int row_h = k->area.h / ROWS;
	struct keyboard_key *key;

	if (k->count == KEYBOARD_MAX_KEYS)
		return;
	key = &k->keys[k->count++];
	memset(key, 0, sizeof(*key));
	key->kind = kind;
	key->text[0] = ch;
	key->button.rect = (SDL_Rect){ k->area.x + k->area.w * *unit / ROW_UNITS, k->area.y + row * row_h,
				       k->area.w * (*unit + units) / ROW_UNITS - k->area.w * *unit / ROW_UNITS - gap,
				       row_h - gap };
	ui_label_set(&key->button.label, k->r, k->font, ui_text, "%s", label ? label : key->text);
	*unit += units;
}

static void add_chars(struct keyboard *k, int row, int *unit, const char *chars)
{
	for (; *chars; chars++)
		add_key(k, row, unit, 2, KIND_CHAR, NULL, *chars);
}

static void free_keys(struct keyboard *k)
{
	for (int i = 0; i < k->count; i++)
		ui_label_free(&k->keys[i].button.label);
	k->count = 0;
	k->pressed = -1;
}

static void build(struct keyboard *k, int layer)
{
	bool symbols = layer == LAYER_SYMBOLS;
	int unit;

	free_keys(k);
	k->layer = layer;

	unit = 0;
	add_chars(k, 0, &unit, letters[layer][0]);
	unit = 1;
	add_chars(k, 1, &unit, letters[layer][1]);
	unit = 0;
	if (symbols)
		add_key(k, 2, &unit, 3, KIND_CHAR, NULL, '_');
	else
		add_key(k, 2, &unit, 3, KIND_SHIFT, layer == LAYER_UPPER ? "SHIFT" : "Shift", 0);
	add_chars(k, 2, &unit, letters[layer][2]);
	add_key(k, 2, &unit, 3, KIND_BACKSPACE, "Del", 0);
	unit = 0;
	add_key(k, 3, &unit, 3, KIND_LAYER, symbols ? "abc" : "123", 0);
	add_key(k, 3, &unit, 2, KIND_CHAR, NULL, ',');
	add_key(k, 3, &unit, 10, KIND_CHAR, "Space", ' ');
	add_key(k, 3, &unit, 2, KIND_CHAR, NULL, '.');
	add_key(k, 3, &unit, 3, KIND_ENTER, "Enter", 0);
}

void keyboard_open(struct keyboard *k, SDL_Renderer *r, TTF_Font *font, const SDL_Rect *area)
{
	memset(k, 0, sizeof(*k));
	k->r = r;
	k->font = font;
	k->area = *area;
	build(k, LAYER_LOWER);
}

enum keyboard_result keyboard_event(struct keyboard *k, const SDL_Event *ev, const char **text)
{
	/* Outlives the layer rebuild that follows a shifted letter. */
	static char typed[2];

	if (ev->type == SDL_MOUSEBUTTONUP && k->pressed >= 0) {
		k->keys[k->pressed].button.pressed = false;
		k->pressed = -1;
		return KEYBOARD_REDRAW;
	}
	if (ev->type != SDL_MOUSEBUTTONDOWN)
		return KEYBOARD_NONE;

	for (int i = 0; i < k->count; i++) {
		struct keyboard_key *key = &k->keys[i];

		if (!ui_hit(&key->button.rect, ev->button.x, ev->button.y))
			continue;
		switch (key->kind) {
		case KIND_SHIFT:
			build(k, k->layer == LAYER_UPPER ? LAYER_LOWER : LAYER_UPPER);
			return KEYBOARD_REDRAW;
		case KIND_LAYER:
			build(k, k->layer == LAYER_SYMBOLS ? LAYER_LOWER : LAYER_SYMBOLS);
			return KEYBOARD_REDRAW;
		case KIND_BACKSPACE:
		case KIND_ENTER:
			key->button.pressed = true;
			k->pressed = i;
			return key->kind == KIND_ENTER ? KEYBOARD_ENTER : KEYBOARD_BACKSPACE;
		default:
			typed[0] = key->text[0];
			*text = typed;
			/* Shift applies to one letter. */
			if (k->layer == LAYER_UPPER) {
				build(k, LAYER_LOWER);
			} else {
				key->button.pressed = true;
				k->pressed = i;
			}
			return KEYBOARD_TEXT;
		}
	}
	return KEYBOARD_NONE;
}

void keyboard_draw(const struct keyboard *k)
{
	for (int i = 0; i < k->count; i++)
		ui_button_draw(&k->keys[i].button, k->r);
}

void keyboard_close(struct keyboard *k)
{
	free_keys(k);
}
