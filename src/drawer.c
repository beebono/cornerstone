/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "drawer.h"

#include <string.h>

#include "userapps.h"

#define COLUMNS 3
#define ROWS 3

static const struct app_def *const apps[] = { &calc_app, &notes_app, &sketch_app, &reader_app, &music_app,
					      &youtube_app, &typer_app };

#define BUILTINS ((int)SDL_arraysize(apps))

Uint32 app_activity_event;

/* With more apps than tiles, the last tile of every page turns to the next page. */
static int page_size(const struct drawer *d)
{
	return d->total > DRAWER_MAX_APPS ? DRAWER_MAX_APPS - 1 : DRAWER_MAX_APPS;
}

/* Labels the tiles for the current page: built-in apps first, then the user's. */
static void fill(struct drawer *d)
{
	int per = page_size(d);
	int first = d->page * per;
	int max_w = d->tiles[0].rect.w - d->area.h / 16;

	if (first >= d->total)
		first = d->page = 0;
	d->count = d->total - first < per ? d->total - first : per;
	for (int i = 0; i < d->count; i++) {
		int app = first + i;

		ui_label_set_fit(&d->tiles[i].label, d->ctx.r, d->ctx.font, ui_text, max_w,
				 app < BUILTINS ? apps[app]->name : userapps_name(app - BUILTINS));
	}
	d->more = d->total > per;
	if (d->more)
		ui_label_set(&d->tiles[DRAWER_MAX_APPS - 1].label, d->ctx.r, d->ctx.font, ui_muted, "More...");
}

bool drawer_awake(void)
{
	for (size_t i = 0; i < SDL_arraysize(apps); i++)
		if (apps[i]->awake && apps[i]->awake())
			return true;
	return user_app.awake();
}

void drawer_init(struct drawer *d, const struct app_ctx *ctx)
{
	if (!app_activity_event)
		app_activity_event = SDL_RegisterEvents(1);
	memset(d, 0, sizeof(*d));
	d->ctx = *ctx;
	d->total = BUILTINS + userapps_scan();
}

void drawer_layout(struct drawer *d, const SDL_Rect *area, const SDL_Rect *app_area)
{
	int gap = area->h / 16;
	int w = (area->w - gap * (COLUMNS - 1)) / COLUMNS;
	int h = (area->h - gap * (ROWS - 1)) / ROWS;

	d->area = *area;
	d->app_area = *app_area;
	for (int i = 0; i < DRAWER_MAX_APPS; i++)
		d->tiles[i].rect = (SDL_Rect){ area->x + (i % COLUMNS) * (w + gap),
					       area->y + (i / COLUMNS) * (h + gap), w, h };
	fill(d);
	/* An open app gets the new size by reopening; its state lives outside open/close.
	 * Not a user app: reopening would start it again, and KWin sizes its window. */
	if (d->active && d->active != &user_app) {
		d->active->close();
		d->active->open(&d->ctx, app_area);
	}
}

void drawer_show(struct drawer *d)
{
	/* Apps added since the last time show up without a restart. */
	d->total = BUILTINS + userapps_scan();
	d->page = 0;
	fill(d);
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

void drawer_reset(struct drawer *d)
{
	if (d->active)
		d->active->close();
	d->active = NULL;
	d->open = false;
	for (int i = 0; i < BUILTINS; i++)
		if (apps[i]->stop)
			apps[i]->stop();
}

bool drawer_event(struct drawer *d, const SDL_Event *ev)
{
	if (d->active == &user_app) {
		/* The app ended by itself: back to the grid. */
		if (!user_app.event(ev))
			return false;
		d->active->close();
		d->active = NULL;
		return true;
	}
	if (d->active)
		return d->active->event(ev);
	if (ev->type != SDL_MOUSEBUTTONDOWN)
		return false;
	if (d->more && ui_hit(&d->tiles[DRAWER_MAX_APPS - 1].rect, ev->button.x, ev->button.y)) {
		d->page++;
		fill(d);
		return true;
	}
	for (int i = 0; i < d->count; i++) {
		int app = d->page * page_size(d) + i;

		if (!ui_hit(&d->tiles[i].rect, ev->button.x, ev->button.y))
			continue;
		if (app < BUILTINS) {
			d->active = apps[app];
		} else {
			userapps_select(app - BUILTINS);
			d->active = &user_app;
		}
		d->active->open(&d->ctx, &d->app_area);
		return true;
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
	if (d->more)
		ui_button_draw(&d->tiles[DRAWER_MAX_APPS - 1], d->ctx.r);
}

void drawer_free(struct drawer *d)
{
	if (d->active)
		d->active->close();
	d->active = NULL;
	for (int i = 0; i < BUILTINS; i++)
		if (apps[i]->shutdown)
			apps[i]->shutdown();
	for (int i = 0; i < DRAWER_MAX_APPS; i++)
		ui_label_free(&d->tiles[i].label);
}
