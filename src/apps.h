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
	/* Optional: stop anything still playing, open or not. A game has taken the
	 * bottom screen, so nothing can be seen or touched there to stop it. */
	void (*stop)(void);
	/* Optional: true while the screen should not dim, e.g. a video is playing.
	 * Asked whether the app is open or not. */
	bool (*awake)(void);
};

/* Pushing an event of this type counts as a touch: it wakes a dimmed screen and
 * restarts the idle timer. For touches that land on a helper's window instead. */
extern Uint32 app_activity_event;

/* Where the Apps/Back button sits in a window of w x h pixels. While a user app
 * has the panel, the button is a window of its own on top of it, like a notch;
 * the ROCKNIX KWin rule "rocknix-cornerstone-back" puts it there with the same sums. */
static inline SDL_Rect app_nav_rect(int w, int h)
{
	int bw = w / 4, bh = h / 10;

	return (SDL_Rect){ (w - bw) / 2, h - bh - h / 30, bw, bh };
}

extern const struct app_def calc_app;
extern const struct app_def notes_app;
extern const struct app_def sketch_app;
extern const struct app_def reader_app;
extern const struct app_def music_app;
extern const struct app_def youtube_app;
extern const struct app_def typer_app;

#endif
