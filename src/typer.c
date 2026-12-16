/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The touch keyboard on its own, typing into whatever has focus on the top
 * screen, so nothing ever needs the system's on-screen keyboard. */
#include <errno.h>
#include <string.h>

#include <linux/input-event-codes.h>

#include "apps.h"
#include "keyboard.h"
#include "vkbd.h"

static struct {
	struct app_ctx ctx;
	SDL_Rect hint_area;
	struct ui_label hint;
	struct keyboard keyboard;
} view;

static void typer_open(const struct app_ctx *ctx, const SDL_Rect *area)
{
	int hint_h = area->h / 8;
	SDL_Rect keys = { area->x, area->y + hint_h, area->w, area->h - hint_h };

	view.ctx = *ctx;
	view.hint_area = (SDL_Rect){ area->x, area->y, area->w, hint_h };
	/* The device stays until Cornerstone exits: every new input device restarts
	 * ROCKNIX's input_sense, so it is made once, not on every open. */
	if (vkbd_open())
		ui_label_set_fit(&view.hint, ctx->r, ctx->font, ui_muted, area->w,
				 "Types into the game or app on the top screen");
	else
		ui_label_set(&view.hint, ctx->r, ctx->font, ui_text, "Can't make a keyboard device: %s",
			     strerror(errno));
	keyboard_open(&view.keyboard, ctx->r, ctx->font, &keys);
}

static bool typer_event(const SDL_Event *ev)
{
	const char *text = NULL;

	switch (keyboard_event(&view.keyboard, ev, &text)) {
	case KEYBOARD_NONE:
		return false;
	case KEYBOARD_TEXT:
		for (; text && *text; text++)
			vkbd_type(*text);
		break;
	case KEYBOARD_BACKSPACE:
		vkbd_key(KEY_BACKSPACE);
		break;
	case KEYBOARD_ENTER:
		vkbd_key(KEY_ENTER);
		break;
	case KEYBOARD_REDRAW:
		break;
	}
	return true;
}

static void typer_draw(void)
{
	ui_label_draw_centered(&view.hint, view.ctx.r, &view.hint_area);
	keyboard_draw(&view.keyboard);
}

static void typer_close(void)
{
	keyboard_close(&view.keyboard);
	ui_label_free(&view.hint);
}

const struct app_def typer_app = {
	.name = "Keyboard",
	.open = typer_open,
	.event = typer_event,
	.draw = typer_draw,
	.close = typer_close,
	.shutdown = vkbd_close,
};
