/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_DRAWER_H
#define CORNERSTONE_DRAWER_H

#include "apps.h"
#include "ui.h"

#define DRAWER_MAX_APPS 9

/* The app grid, and the app opened from it. */
struct drawer {
	struct app_ctx ctx;
	SDL_Rect area;
	/* An open app also gets the space of the clock bar, which is hidden then. */
	SDL_Rect app_area;
	struct ui_button tiles[DRAWER_MAX_APPS];
	/* Tiles with an app on the current page, and apps on all pages together. */
	int count;
	int total;
	int page;
	/* The last tile is "More..." instead of an app. */
	bool more;
	const struct app_def *active;
	bool open;
};

void drawer_init(struct drawer *d, const struct app_ctx *ctx);
void drawer_layout(struct drawer *d, const SDL_Rect *area, const SDL_Rect *app_area);
void drawer_show(struct drawer *d);
/* Leaves the open app for the grid, or the grid for the home screen. */
void drawer_back(struct drawer *d);
/* Closes the open app and the drawer, and stops what apps still play. */
void drawer_reset(struct drawer *d);
bool drawer_event(struct drawer *d, const SDL_Event *ev);
void drawer_draw(const struct drawer *d);
void drawer_free(struct drawer *d);
/* True while some app wants the screen kept lit. */
bool drawer_awake(void);

#endif
