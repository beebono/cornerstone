/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "drawer.h"

#include <string.h>

#define COLUMNS 3
#define ROWS 3

static const struct app_def *const apps[] = { &calc_app, &notes_app, &sketch_app, &reader_app, &music_app,
					      &youtube_app };

Uint32 app_activity_event;

bool drawer_awake(void)
{
	for (size_t i = 0; i < SDL_arraysize(apps); i++)
		if (apps[i]->awake && apps[i]->awake())
			return true;
	return false;
}

void drawer_init(struct drawer *d, const struct app_ctx *ctx)
{
	if (!app_activity_event)
		app_activity_event = SDL_RegisterEvents(1);
	memset(d, 0, sizeof(*d));
	d->ctx = *ctx;
	d->count = (int)SDL_arraysize(apps);
	if (d->count > DRAWER_MAX_APPS)
		d->count = DRAWER_MAX_APPS;
	for (int i = 0; i < d->count; i++)
		ui_label_set(&d->tiles[i].label, ctx->r, ctx->font, ui_text, "%s", apps[i]->name);
}

void drawer_layout(struct drawer *d, const SDL_Rect *area, const SDL_Rect *app_area)
{
	int gap = area->h / 16;
	int w = (area->w - gap * (COLUMNS - 1)) / COLUMNS;
	int h = (area->h - gap * (ROWS - 1)) / ROWS;

	d->area = *area;
	d->app_area = *app_area;
	for (int i = 0; i < d->count; i++)
		d->tiles[i].rect = (SDL_Rect){ area->x + (i % COLUMNS) * (w + gap),
					       area->y + (i / COLUMNS) * (h + gap), w, h };
	/* An open app gets the new size by reopening; its state lives outside open/close. */
	if (d->active) {
		d->active->close();
		d->active->open(&d->ctx, app_area);
	}
}

void drawer_show(struct drawer *d)
{
	d->open = true;
}

void drawer_back(struct drawer *d)
{
	if (d->active && d->active->back && d->active->back())
		return;
	if (d->active) {
		d->active->close();
		d->active = NULL;
	} else {
		d->open = false;
	}
}

bool drawer_event(struct drawer *d, const SDL_Event *ev)
{
	if (d->active)
		return d->active->event(ev);
	if (ev->type != SDL_MOUSEBUTTONDOWN)
		return false;
	for (int i = 0; i < d->count; i++) {
		if (ui_hit(&d->tiles[i].rect, ev->button.x, ev->button.y)) {
			d->active = apps[i];
			d->active->open(&d->ctx, &d->app_area);
			return true;
		}
	}
	return false;
}

void drawer_draw(const struct drawer *d)
{
	if (d->active) {
		d->active->draw();
		return;
	}
	for (int i = 0; i < d->count; i++)
		ui_button_draw(&d->tiles[i], d->ctx.r);
}

void drawer_free(struct drawer *d)
{
	if (d->active)
		d->active->close();
	d->active = NULL;
	for (int i = 0; i < d->count; i++)
		if (apps[i]->shutdown)
			apps[i]->shutdown();
	for (int i = 0; i < d->count; i++)
		ui_label_free(&d->tiles[i].label);
}
