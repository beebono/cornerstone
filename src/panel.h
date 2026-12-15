/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_PANEL_H
#define CORNERSTONE_PANEL_H

#include <stdbool.h>

#include "backlight.h"
#include "metrics.h"
#include "settings.h"
#include "ui.h"

#define PANEL_MAX_CHOICES 12
#define PANEL_NAME_MAX 24
#define PANEL_BACKLIGHTS 2

enum { SL_BACKLIGHT0, SL_BACKLIGHT1, SL_VOLUME, SL_COUNT };
enum { OPT_CPU, OPT_GPU, OPT_FAN, OPT_DIM_AFTER, OPT_DIM_LEVEL, OPT_THEME, OPT_COUNT };

struct panel_choices {
	char names[PANEL_MAX_CHOICES][PANEL_NAME_MAX];
	int count;
};

/* Quick settings: brightness, volume, governors, fan profile and idle dimming. */
struct panel {
	SDL_Renderer *r;
	TTF_Font *font;
	struct settings settings;
	const struct backlight *dimmer;

	struct ui_slider sliders[SL_COUNT];
	const char *slider_names[SL_COUNT];
	bool slider_used[SL_COUNT];
	Uint64 slider_hold[SL_COUNT];
	int active_slider;

	/* Keeps both backlights at the same percentage; only on two-screen devices. */
	struct ui_check link;
	bool link_used;
	Uint64 link_hold;

	struct ui_option opts[OPT_COUNT];
	struct panel_choices choices[OPT_COUNT];
	char current[OPT_COUNT][PANEL_NAME_MAX];
	bool opt_used[OPT_COUNT];
	Uint64 opt_hold[OPT_COUNT];

	char bl_path[PANEL_BACKLIGHTS][SYSFS_PATH_MAX];
	long bl_max[PANEL_BACKLIGHTS];
	int bl_count;
	int bl_bottom;
	char cpu_gov[SYSFS_PATH_MAX];
	char gpu_gov[SYSFS_PATH_MAX];

	/* Idle dimming of the bottom panel, read by the main loop. 0 seconds disables it. */
	int dim_seconds;
	int dim_percent;
};

void panel_init(struct panel *p, SDL_Renderer *r, TTF_Font *font, const struct metrics *m,
		const struct backlight *dimmer);
void panel_layout(struct panel *p, const SDL_Rect *area);
/* Pulls current values from the system. Returns true when something shown changed. */
bool panel_sync(struct panel *p);
/* Returns true when the event changed something and a redraw is needed. */
bool panel_event(struct panel *p, const SDL_Event *ev);
void panel_draw(const struct panel *p);
void panel_free(struct panel *p);

#endif
