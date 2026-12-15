/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_APPS_H
#define CORNERSTONE_APPS_H

#include <stdbool.h>

#include <SDL.h>
#include <SDL_ttf.h>

struct app_ctx {
	SDL_Renderer *r;
	TTF_Font *font;
	TTF_Font *font_big;
};

/* A built-in drawer app. It allocates in open() and frees everything in close();
 * only one app is open at a time. */
struct app_def {
	const char *name;
	void (*open)(const struct app_ctx *ctx, const SDL_Rect *area);
	/* Returns true when a redraw is needed. */
	bool (*event)(const SDL_Event *ev);
	void (*draw)(void);
	void (*close)(void);
	/* Optional: step back inside the app. Returns false when there is nowhere left
	 * to go, and the drawer then closes the app. */
	bool (*back)(void);
	/* Optional: called once when Cornerstone exits, open or not. */
	void (*shutdown)(void);
};

extern const struct app_def calc_app;
extern const struct app_def notes_app;
extern const struct app_def sketch_app;
extern const struct app_def reader_app;
extern const struct app_def music_app;

#endif
