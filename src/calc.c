/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apps.h"
#include "ui.h"

#define COLUMNS 4
#define ROWS 5
#define KEYS (COLUMNS * ROWS)
/* Room for any "%.12g" result; typing stops at ENTRY_DIGITS characters. */
#define ENTRY_MAX 24
#define ENTRY_DIGITS 15

/* One character per key; the label is what is drawn. */
static const char key_codes[KEYS + 1] = "Cn%/" "789*" "456-" "123+" "0.d=";
static const char *const key_labels[KEYS] = {
	"C", "\xc2\xb1", "%", "\xc3\xb7",
	"7", "8", "9", "\xc3\x97",
	"4", "5", "6", "\xe2\x88\x92",
	"1", "2", "3", "+",
	"0", ".", "Del", "=",
};

/* The arithmetic survives close(); the textures and layout do not. */
static struct {
	char entry[ENTRY_MAX];
	bool entering;
	double acc;
	char op;
	bool error;
} state;

static struct {
	struct app_ctx ctx;
	SDL_Rect display;
	struct ui_label text;
	struct ui_button keys[KEYS];
	int pressed;
} view;

static void compute(double value)
{
	switch (state.op) {
	case '+':
		state.acc += value;
		break;
	case '-':
		state.acc -= value;
		break;
	case '*':
		state.acc *= value;
		break;
	case '/':
		if (value == 0)
			state.error = true;
		else
			state.acc /= value;
		break;
	default:
		state.acc = value;
		break;
	}
	if (!isfinite(state.acc))
		state.error = true;
}

static void set_entry(double value)
{
	snprintf(state.entry, sizeof(state.entry), "%.12g", value);
	state.entering = true;
}

static void press(char key)
{
	size_t len = strlen(state.entry);

	if (key == 'C') {
		memset(&state, 0, sizeof(state));
		return;
	}
	if (state.error)
		return;

	if (key >= '0' && key <= '9') {
		if (!state.entering || strcmp(state.entry, "0") == 0)
			len = 0;
		if (len < ENTRY_DIGITS) {
			state.entry[len] = key;
			state.entry[len + 1] = '\0';
		}
		state.entering = true;
	} else if (key == '.') {
		if (!state.entering)
			strcpy(state.entry, "0.");
		else if (!strchr(state.entry, '.') && len < ENTRY_DIGITS)
			strcat(state.entry, ".");
		state.entering = true;
	} else if (key == 'd') {
		if (!state.entering)
			return;
		state.entry[len ? len - 1 : 0] = '\0';
		if (!*state.entry || strcmp(state.entry, "-") == 0)
			strcpy(state.entry, "0");
	} else if (key == 'n') {
		set_entry(-(state.entering ? atof(state.entry) : state.acc));
	} else if (key == '%') {
		set_entry((state.entering ? atof(state.entry) : state.acc) / 100);
	} else if (key == '=') {
		compute(state.entering ? atof(state.entry) : state.acc);
		state.op = 0;
		state.entering = false;
	} else {
		/* An operator right after another one only replaces it. */
		if (state.entering)
			compute(atof(state.entry));
		state.op = key;
		state.entering = false;
	}
}

static void show(void)
{
	char buf[32];

	if (state.error)
		snprintf(buf, sizeof(buf), "Error");
	else if (state.entering)
		snprintf(buf, sizeof(buf), "%s", state.entry);
	else
		snprintf(buf, sizeof(buf), "%.12g", state.acc);
	ui_label_set(&view.text, view.ctx.r, view.ctx.font_big, ui_text, "%s", buf);
}

static void calc_open(const struct app_ctx *ctx, const SDL_Rect *area)
{
	int gap = area->h / 40;
	int display_h = area->h / 5;
	int w = (area->w - gap * (COLUMNS - 1)) / COLUMNS;
	int h = (area->h - display_h - gap * ROWS) / ROWS;

	memset(&view, 0, sizeof(view));
	view.ctx = *ctx;
	view.pressed = -1;
	view.display = (SDL_Rect){ area->x, area->y, area->w, display_h };
	for (int i = 0; i < KEYS; i++) {
		view.keys[i].rect = (SDL_Rect){ area->x + (i % COLUMNS) * (w + gap),
						area->y + display_h + gap + (i / COLUMNS) * (h + gap), w, h };
		ui_label_set(&view.keys[i].label, ctx->r, ctx->font, ui_text, "%s", key_labels[i]);
	}
	show();
}

static bool calc_event(const SDL_Event *ev)
{
	if (ev->type == SDL_MOUSEBUTTONUP && view.pressed >= 0) {
		view.keys[view.pressed].pressed = false;
		view.pressed = -1;
		return true;
	}
	if (ev->type != SDL_MOUSEBUTTONDOWN)
		return false;
	for (int i = 0; i < KEYS; i++) {
		if (ui_hit(&view.keys[i].rect, ev->button.x, ev->button.y)) {
			view.keys[i].pressed = true;
			view.pressed = i;
			press(key_codes[i]);
			show();
			return true;
		}
	}
	return false;
}

static void calc_draw(void)
{
	SDL_Renderer *r = view.ctx.r;

	SDL_SetRenderDrawColor(r, 0x1c, 0x1f, 0x27, 0xff);
	SDL_RenderFillRect(r, &view.display);
	ui_label_draw(&view.text, r, view.display.x + view.display.w - view.text.w - view.display.h / 4,
		      view.display.y + (view.display.h - view.text.h) / 2);
	for (int i = 0; i < KEYS; i++)
		ui_button_draw(&view.keys[i], r);
}

static void calc_close(void)
{
	ui_label_free(&view.text);
	for (int i = 0; i < KEYS; i++)
		ui_label_free(&view.keys[i].label);
}

const struct app_def calc_app = {
	.name = "Calculator",
	.open = calc_open,
	.event = calc_event,
	.draw = calc_draw,
	.close = calc_close,
};
