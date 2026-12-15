/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL_image.h>

#include "apps.h"
#include "game.h"
#include "sysfs.h"
#include "ui.h"

#define SKETCH_DIR "/storage/.config/cornerstone/sketches"
#define FORMAT SDL_PIXELFORMAT_ARGB8888
#define PAPER 0xff1c1f27u

static const Uint32 palette[] = { 0xffe6e8ecu, 0xffef5350u, 0xffffca28u, 0xff66bb6au, 0xff4c8df6u };

enum { COLORS = SDL_arraysize(palette), BTN_ERASER = COLORS, BTN_SIZE, BTN_CLEAR, BTN_COUNT };

/* The drawing lives in the surface; the texture is its copy on the GPU,
 * updated only where a stroke touched it. Both exist only while the app is open. */
static struct {
	struct app_ctx ctx;
	SDL_Rect canvas;
	SDL_Surface *surface;
	SDL_Texture *texture;
	struct ui_button buttons[BTN_COUNT];
	char path[SYSFS_PATH_MAX];
	int color;
	bool eraser, thick;
	bool drawing;
	int last_x, last_y;
	bool unsaved;
	bool confirm_clear;
} view;

static void upload(const SDL_Rect *rect)
{
	SDL_Rect whole = { 0, 0, view.surface->w, view.surface->h };
	SDL_Rect r;

	if (!view.texture || !SDL_IntersectRect(rect ? rect : &whole, &whole, &r))
		return;
	SDL_UpdateTexture(view.texture, &r,
			  (Uint8 *)view.surface->pixels + r.y * view.surface->pitch + r.x * 4, view.surface->pitch);
}

static void load(void)
{
	SDL_Surface *file, *same;

	SDL_FillRect(view.surface, NULL, PAPER);
	if (!*view.path || !(file = IMG_Load(view.path)))
		return;
	same = SDL_ConvertSurfaceFormat(file, FORMAT, 0);
	SDL_FreeSurface(file);
	if (!same)
		return;
	/* A sketch made at another panel size is stretched to fit. */
	SDL_SetSurfaceBlendMode(same, SDL_BLENDMODE_NONE);
	SDL_BlitScaled(same, NULL, view.surface, NULL);
	SDL_FreeSurface(same);
}

static void save(void)
{
	if (!view.unsaved || !view.surface || !*view.path)
		return;
	if (IMG_SavePNG(view.surface, view.path) == 0)
		view.unsaved = false;
	else
		fprintf(stderr, "sketch: %s: %s\n", view.path, IMG_GetError());
}

static int radius(void)
{
	int r = view.canvas.h / 160 + 1;

	if (view.thick)
		r *= 3;
	return view.eraser ? r * 3 : r;
}

static void stamp(int cx, int cy, int r, Uint32 pixel)
{
	SDL_Surface *s = view.surface;

	for (int dy = -r; dy <= r; dy++) {
		int y = cy + dy;

		if (y < 0 || y >= s->h)
			continue;
		Uint32 *row = (Uint32 *)((Uint8 *)s->pixels + y * s->pitch);
		for (int dx = -r; dx <= r; dx++) {
			int x = cx + dx;

			if (x >= 0 && x < s->w && dx * dx + dy * dy <= r * r)
				row[x] = pixel;
		}
	}
}

/* Canvas coordinates. A stroke is a run of round stamps, so it has no gaps or flat ends. */
static void stroke(int x0, int y0, int x1, int y1)
{
	int r = radius();
	Uint32 pixel = view.eraser ? PAPER : palette[view.color];
	int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
	SDL_Rect touched = { (x0 < x1 ? x0 : x1) - r, (y0 < y1 ? y0 : y1) - r,
			     abs(x1 - x0) + 2 * r + 1, abs(y1 - y0) + 2 * r + 1 };

	for (int i = 0; i <= steps; i++)
		stamp(x0 + (steps ? (x1 - x0) * i / steps : 0), y0 + (steps ? (y1 - y0) * i / steps : 0), r, pixel);
	upload(&touched);
	view.unsaved = true;
}

static void label(int button, const char *text)
{
	ui_label_set(&view.buttons[button].label, view.ctx.r, view.ctx.font, ui_text, "%s", text);
}

static void set_confirm(bool on)
{
	view.confirm_clear = on;
	label(BTN_CLEAR, on ? "Sure?" : "Clear");
}

static void sketch_open(const struct app_ctx *ctx, const SDL_Rect *area)
{
	/* Width of each button in units: one per colour, two for the labelled ones. */
	int units = COLORS + 2 * (BTN_COUNT - COLORS);
	int gap = area->h / 40;
	int bar_h = area->h / 7;
	char dir[SYSFS_PATH_MAX], name[128];
	int unit = 0;

	memset(&view, 0, sizeof(view));
	view.ctx = *ctx;
	for (int i = 0; i < BTN_COUNT; i++) {
		int w = i < COLORS ? 1 : 2;

		view.buttons[i].rect = (SDL_Rect){ area->x + area->w * unit / units, area->y,
						   area->w * (unit + w) / units - area->w * unit / units - gap, bar_h };
		unit += w;
	}
	view.canvas = (SDL_Rect){ area->x, area->y + bar_h + gap, area->w, area->h - bar_h - gap };
	label(BTN_ERASER, "Eraser");
	label(BTN_SIZE, "Thin");
	label(BTN_CLEAR, "Clear");

	game_context_name(name, sizeof(name));
	if (sysfs_resolve(dir, sizeof(dir), SKETCH_DIR)) {
		sysfs_make_dirs(dir);
		if (!sysfs_resolve(view.path, sizeof(view.path), SKETCH_DIR "/%s.png", name))
			view.path[0] = '\0';
	}

	view.surface = SDL_CreateRGBSurfaceWithFormat(0, view.canvas.w, view.canvas.h, 32, FORMAT);
	if (!view.surface)
		return;
	view.texture = SDL_CreateTexture(ctx->r, FORMAT, SDL_TEXTUREACCESS_STREAMING, view.canvas.w, view.canvas.h);
	load();
	upload(NULL);
}

static bool press_button(int i)
{
	bool was_confirming = view.confirm_clear;

	set_confirm(false);
	if (i < COLORS) {
		view.color = i;
		view.eraser = false;
	} else if (i == BTN_ERASER) {
		view.eraser = !view.eraser;
	} else if (i == BTN_SIZE) {
		view.thick = !view.thick;
		label(BTN_SIZE, view.thick ? "Thick" : "Thin");
	} else if (!was_confirming) {
		set_confirm(true);
	} else {
		SDL_FillRect(view.surface, NULL, PAPER);
		upload(NULL);
		view.unsaved = true;
	}
	view.buttons[BTN_ERASER].pressed = view.eraser;
	return true;
}

static bool sketch_event(const SDL_Event *ev)
{
	int x, y;

	if (!view.surface)
		return false;
	switch (ev->type) {
	case SDL_MOUSEBUTTONDOWN:
		for (int i = 0; i < BTN_COUNT; i++)
			if (ui_hit(&view.buttons[i].rect, ev->button.x, ev->button.y))
				return press_button(i);
		if (!ui_hit(&view.canvas, ev->button.x, ev->button.y))
			return false;
		set_confirm(false);
		view.drawing = true;
		view.last_x = ev->button.x - view.canvas.x;
		view.last_y = ev->button.y - view.canvas.y;
		stroke(view.last_x, view.last_y, view.last_x, view.last_y);
		return true;
	case SDL_MOUSEMOTION:
		if (!view.drawing)
			return false;
		x = ev->motion.x - view.canvas.x;
		y = ev->motion.y - view.canvas.y;
		stroke(view.last_x, view.last_y, x, y);
		view.last_x = x;
		view.last_y = y;
		return true;
	case SDL_MOUSEBUTTONUP:
		view.drawing = false;
		return false;
	}
	return false;
}

static void sketch_draw(void)
{
	SDL_Renderer *r = view.ctx.r;

	for (int i = 0; i < BTN_COUNT; i++) {
		SDL_Rect inner = view.buttons[i].rect;
		Uint32 c = i < COLORS ? palette[i] : 0;

		if (i >= COLORS) {
			ui_button_draw(&view.buttons[i], r);
			continue;
		}
		/* The colour in use gets a light frame. */
		if (i == view.color && !view.eraser) {
			SDL_SetRenderDrawColor(r, ui_text.r, ui_text.g, ui_text.b, 0xff);
			SDL_RenderFillRect(r, &inner);
		}
		inner.x += inner.h / 8;
		inner.y += inner.h / 8;
		inner.w -= inner.h / 4;
		inner.h -= inner.h / 4;
		SDL_SetRenderDrawColor(r, (c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, 0xff);
		SDL_RenderFillRect(r, &inner);
	}
	if (view.texture)
		SDL_RenderCopy(r, view.texture, NULL, &view.canvas);
}

static void sketch_close(void)
{
	save();
	for (int i = 0; i < BTN_COUNT; i++)
		ui_label_free(&view.buttons[i].label);
	if (view.texture)
		SDL_DestroyTexture(view.texture);
	if (view.surface)
		SDL_FreeSurface(view.surface);
	view.texture = NULL;
	view.surface = NULL;
}

const struct app_def sketch_app = {
	.name = "Sketch",
	.open = sketch_open,
	.event = sketch_event,
	.draw = sketch_draw,
	.close = sketch_close,
};
