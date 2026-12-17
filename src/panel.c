/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "panel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "helper.h"

/* After a change, ignore polled values this long so the old one doesn't flash back. */
#define HOLD_MS 2000
#define DEFAULT_DIM_SECONDS 30
#define DEFAULT_DIM_PERCENT 10
#define MIN_BRIGHTNESS 5

static const int dim_after_values[] = { 0, 15, 30, 60, 120, 300 };
static const char *const dim_after_names[] = { "Off", "15 s", "30 s", "1 min", "2 min", "5 min" };
static const int dim_level_values[] = { 0, 5, 10, 20, 30 };
static const char *const dim_level_names[] = { "0%", "5%", "10%", "20%", "30%" };
static const char *const fan_names[] = { "auto", "quiet", "moderate", "aggressive" };
static const char *const opt_captions[OPT_COUNT] = { "CPU", "GPU", "Fan", "Dim after", "Dim to", "Theme" };

static bool sibling(char *out, size_t n, const char *path, const char *name)
{
	const char *slash = strrchr(path, '/');

	if (!slash)
		return false;
	int len = snprintf(out, n, "%.*s/%s", (int)(slash - path), path, name);
	return len > 0 && (size_t)len < n;
}

static void add_choice(struct panel_choices *c, const char *name)
{
	if (c->count < PANEL_MAX_CHOICES)
		snprintf(c->names[c->count++], PANEL_NAME_MAX, "%s", name);
}

static void add_choices(struct panel_choices *c, const char *const *names, size_t n)
{
	for (size_t i = 0; i < n; i++)
		add_choice(c, names[i]);
}

static void load_choices(struct panel_choices *c, const char *path)
{
	char buf[256];
	char *save;

	if (!sysfs_read_str(path, buf, sizeof(buf)))
		return;
	for (char *tok = strtok_r(buf, " ", &save); tok; tok = strtok_r(NULL, " ", &save))
		add_choice(c, tok);
}

static int find_choice(const struct panel_choices *c, const char *name)
{
	for (int i = 0; i < c->count; i++)
		if (strcmp(c->names[i], name) == 0)
			return i;
	return -1;
}

static bool show_slider(struct panel *p, int i, int value)
{
	struct ui_slider *s = &p->sliders[i];

	if (value < s->min)
		value = s->min;
	if (value > 100)
		value = 100;
	s->value = value;
	return ui_label_set(&s->caption, p->r, p->font, ui_text, "%s  %d%%", p->slider_names[i], value);
}

static bool show_option(struct panel *p, int i, const char *name)
{
	char copy[PANEL_NAME_MAX];

	snprintf(copy, sizeof(copy), "%s", name);
	memcpy(p->current[i], copy, sizeof(copy));
	/* Shown short to fit the box and to read like the CPU governor; the real name is still what gets set. */
	if (i == OPT_GPU && strcmp(copy, "simple_ondemand") == 0)
		return ui_label_set(&p->opts[i].value, p->r, p->font, ui_text, "ondemand");
	return ui_label_set(&p->opts[i].value, p->r, p->font, ui_text, "%s", copy);
}

static void init_backlights(struct panel *p)
{
	char found[PANEL_BACKLIGHTS][SYSFS_PATH_MAX];
	char max_path[SYSFS_PATH_MAX];
	char bottom[SYSFS_PATH_MAX] = "";
	const char *name = getenv("DEVICE_SECOND_SCREEN_BACKLIGHT");
	/* Same order as the ROCKNIX brightness script, which numbers screens from 1. */
	int n = sysfs_glob("/sys/class/backlight/*/brightness", found, PANEL_BACKLIGHTS);

	if (name && *name)
		sysfs_resolve(bottom, sizeof(bottom), "/sys/class/backlight/%s/brightness", name);
	p->bl_bottom = -1;
	for (int i = 0; i < n; i++) {
		if (!sibling(max_path, sizeof(max_path), found[i], "max_brightness") ||
		    !sysfs_read_long(max_path, &p->bl_max[i]) || p->bl_max[i] <= 0)
			break;
		strcpy(p->bl_path[i], found[i]);
		p->bl_count = i + 1;
		if (strcmp(found[i], bottom) == 0)
			p->bl_bottom = i;
	}
	for (int i = 0; i < p->bl_count; i++) {
		p->slider_used[i] = true;
		p->sliders[i].min = MIN_BRIGHTNESS;
		if (p->bl_count == 1)
			p->slider_names[i] = "Brightness";
		else
			p->slider_names[i] = i == p->bl_bottom ? "Bottom screen" : "Top screen";
	}
}

void panel_init(struct panel *p, SDL_Renderer *r, TTF_Font *font, const struct metrics *m,
		const struct backlight *dimmer)
{
	char path[SYSFS_PATH_MAX];
	const char *fan = getenv("DEVICE_HAS_FAN");

	memset(p, 0, sizeof(*p));
	p->r = r;
	p->font = font;
	p->dimmer = dimmer;
	p->active_slider = -1;
	p->dim_seconds = DEFAULT_DIM_SECONDS;
	p->dim_percent = DEFAULT_DIM_PERCENT;
	settings_init(&p->settings);

	init_backlights(p);
	p->link_used = p->bl_count == PANEL_BACKLIGHTS;
	ui_label_set(&p->link.caption, r, font, ui_muted, "Link screens");
	p->slider_used[SL_VOLUME] = true;
	p->slider_names[SL_VOLUME] = "Volume";
	show_slider(p, SL_VOLUME, 50);

	sysfs_resolve(p->cpu_gov, sizeof(p->cpu_gov), "/sys/devices/system/cpu/cpufreq/policy0/scaling_governor");
	if (sibling(path, sizeof(path), p->cpu_gov, "scaling_available_governors"))
		load_choices(&p->choices[OPT_CPU], path);
	p->opt_used[OPT_CPU] = p->choices[OPT_CPU].count > 0;

	if (m->gpu_freq_count && sibling(p->gpu_gov, sizeof(p->gpu_gov), m->gpu_freq[0], "governor") &&
	    sibling(path, sizeof(path), m->gpu_freq[0], "available_governors"))
		load_choices(&p->choices[OPT_GPU], path);
	p->opt_used[OPT_GPU] = p->choices[OPT_GPU].count > 0;

	add_choices(&p->choices[OPT_FAN], fan_names, SDL_arraysize(fan_names));
	p->opt_used[OPT_FAN] = fan && strcmp(fan, "true") == 0;

	add_choices(&p->choices[OPT_DIM_AFTER], dim_after_names, SDL_arraysize(dim_after_names));
	add_choices(&p->choices[OPT_DIM_LEVEL], dim_level_names, SDL_arraysize(dim_level_names));
	p->opt_used[OPT_DIM_AFTER] = p->opt_used[OPT_DIM_LEVEL] = dimmer->present;
	for (const char *const *name = ui_theme_names(); *name; name++)
		add_choice(&p->choices[OPT_THEME], *name);
	p->opt_used[OPT_THEME] = true;

	for (int i = 0; i < OPT_COUNT; i++)
		ui_label_set(&p->opts[i].caption, r, font, ui_muted, "%s", opt_captions[i]);
	panel_sync(p);
}

void panel_layout(struct panel *p, const SDL_Rect *area)
{
	int gap = area->h / 16;
	int left_w = (area->w - gap) * 42 / 100;
	int right_x = area->x + left_w + gap;
	int right_w = area->w - left_w - gap;
	/* Three sliders take two sevenths each; the link checkbox gets the last one. */
	int slot = p->link_used ? area->h * 2 / 7 : area->h / SL_COUNT;
	int row = area->h / OPT_COUNT;
	int y = area->y;
	int n = 0;

	/* Sliders are indexed by backlight number, but the top screen is shown first. */
	int order[SL_COUNT] = { SL_BACKLIGHT0, SL_BACKLIGHT1, SL_VOLUME };

	if (p->bl_bottom == SL_BACKLIGHT0 && p->bl_count == PANEL_BACKLIGHTS) {
		order[0] = SL_BACKLIGHT1;
		order[1] = SL_BACKLIGHT0;
	}
	for (int k = 0; k < SL_COUNT; k++) {
		int i = order[k];

		if (!p->slider_used[i])
			continue;
		if (i == SL_VOLUME && p->link_used) {
			p->link.rect = (SDL_Rect){ area->x, y, left_w, area->h / 7 - gap / 2 };
			y += area->h / 7;
		}
		p->sliders[i].rect = (SDL_Rect){ area->x, y, left_w, slot - gap };
		y += slot;
	}
	for (int i = 0; i < OPT_COUNT; i++) {
		struct ui_option *o = &p->opts[i];

		if (!p->opt_used[i])
			continue;
		o->rect = (SDL_Rect){ right_x, area->y + n * row, right_w, row - gap / 4 };
		o->box = o->rect;
		o->box.w = right_w * 66 / 100;
		o->box.x = right_x + right_w - o->box.w;
		n++;
	}
}

static bool sync_dim(struct panel *p, int opt, const char *stored, int fallback, int *value,
		     const int *values, const char *unit)
{
	char name[PANEL_NAME_MAX];
	int v = *stored ? atoi(stored) : fallback;

	*value = v;
	for (int i = 0; i < p->choices[opt].count; i++)
		if (values[i] == v)
			return show_option(p, opt, p->choices[opt].names[i]);
	snprintf(name, sizeof(name), "%d%s", v, unit);
	return show_option(p, opt, name);
}

bool panel_sync(struct panel *p)
{
	Uint64 now = SDL_GetTicks64();
	char name[PANEL_NAME_MAX];
	bool changed = false;
	long v;

	settings_refresh(&p->settings);

	for (int i = 0; i < p->bl_count; i++) {
		/* A dimmed bottom panel reads back the dim level, not the user's setting. */
		if (p->active_slider == i || now < p->slider_hold[i] || (i == p->bl_bottom && p->dimmer->dimmed))
			continue;
		if (sysfs_read_long(p->bl_path[i], &v))
			changed |= show_slider(p, i, (int)((v * 100 + p->bl_max[i] / 2) / p->bl_max[i]));
	}
	if (p->link_used && now >= p->link_hold) {
		bool linked = strcmp(p->settings.brightness_linked, "1") == 0;

		changed |= linked != p->link.checked;
		p->link.checked = linked;
	}
	if (p->active_slider != SL_VOLUME && now >= p->slider_hold[SL_VOLUME] && *p->settings.volume)
		changed |= show_slider(p, SL_VOLUME, atoi(p->settings.volume));

	if (p->opt_used[OPT_CPU] && now >= p->opt_hold[OPT_CPU] && sysfs_read_str(p->cpu_gov, name, sizeof(name)))
		changed |= show_option(p, OPT_CPU, name);
	if (p->opt_used[OPT_GPU] && now >= p->opt_hold[OPT_GPU] && sysfs_read_str(p->gpu_gov, name, sizeof(name)))
		changed |= show_option(p, OPT_GPU, name);
	if (p->opt_used[OPT_FAN] && now >= p->opt_hold[OPT_FAN])
		changed |= show_option(p, OPT_FAN, *p->settings.fan ? p->settings.fan : "auto");
	if (now >= p->opt_hold[OPT_DIM_AFTER])
		changed |= sync_dim(p, OPT_DIM_AFTER, p->settings.dim_seconds, DEFAULT_DIM_SECONDS,
				    &p->dim_seconds, dim_after_values, " s");
	/* $CORNERSTONE_THEME, when set, wins over the saved choice. */
	if (now >= p->opt_hold[OPT_THEME] && !getenv("CORNERSTONE_THEME") &&
	    SDL_strcasecmp(p->settings.theme, ui_theme.name) != 0) {
		const char *before = ui_theme.name;

		/* An unset or unknown name gives the default, which may be what is shown already. */
		ui_theme_select(p->settings.theme, 0);
		changed |= ui_theme.name != before;
	}
	changed |= show_option(p, OPT_THEME, ui_theme.name);
	if (now >= p->opt_hold[OPT_DIM_LEVEL])
		changed |= sync_dim(p, OPT_DIM_LEVEL, p->settings.dim_percent, DEFAULT_DIM_PERCENT,
				    &p->dim_percent, dim_level_values, "%");
	return changed;
}

static bool linked(const struct panel *p, int i)
{
	return i < p->bl_count && p->link_used && p->link.checked;
}

/* Brightness follows the finger; the setting is saved once on release. */
static void set_backlight(struct panel *p, int i, int value)
{
	show_slider(p, i, value);
	sysfs_write_long(p->bl_path[i], p->bl_max[i] * value / 100);
}

static void drag_slider(struct panel *p, int i, int x)
{
	int value = ui_slider_value_at(&p->sliders[i], x);

	if (value == p->sliders[i].value)
		return;
	if (linked(p, i)) {
		for (int j = 0; j < p->bl_count; j++)
			set_backlight(p, j, value);
	} else if (i < p->bl_count) {
		set_backlight(p, i, value);
	} else {
		show_slider(p, i, value);
	}
}

static void save_backlights(struct panel *p, int value)
{
	char number[12];

	snprintf(number, sizeof(number), "%d", value);
	helper_run("brightness", "all", number);
	for (int j = 0; j < p->bl_count; j++)
		p->slider_hold[j] = SDL_GetTicks64() + HOLD_MS;
}

static void toggle_link(struct panel *p)
{
	/* Linking aligns the bottom screen to the top one. */
	int top = p->bl_bottom == 0 ? 1 : 0;

	p->link.checked = !p->link.checked;
	p->link_hold = SDL_GetTicks64() + HOLD_MS;
	helper_run("set", "cornerstone.brightness.linked", p->link.checked ? "1" : "0");
	if (!p->link.checked)
		return;
	for (int j = 0; j < p->bl_count; j++)
		set_backlight(p, j, p->sliders[top].value);
	save_backlights(p, p->sliders[top].value);
}

static void commit_slider(struct panel *p, int i)
{
	char screen[12], value[12];

	snprintf(value, sizeof(value), "%d", p->sliders[i].value);
	if (linked(p, i)) {
		save_backlights(p, p->sliders[i].value);
		return;
	}
	if (i == SL_VOLUME) {
		helper_run("volume", value, NULL);
	} else {
		snprintf(screen, sizeof(screen), "%d", i + 1);
		helper_run("brightness", screen, value);
	}
	p->slider_hold[i] = SDL_GetTicks64() + HOLD_MS;
}

static void step_option(struct panel *p, int i, int dir)
{
	const struct panel_choices *c = &p->choices[i];
	char number[12];
	int idx = find_choice(c, p->current[i]);

	idx = idx < 0 ? 0 : (idx + dir + c->count) % c->count;
	show_option(p, i, c->names[idx]);
	p->opt_hold[i] = SDL_GetTicks64() + HOLD_MS;

	switch (i) {
	case OPT_CPU:
		helper_run("cpu-gov", c->names[idx], NULL);
		break;
	case OPT_GPU:
		helper_run("gpu-gov", c->names[idx], NULL);
		break;
	case OPT_FAN:
		helper_run("fan", c->names[idx], NULL);
		break;
	case OPT_DIM_AFTER:
		p->dim_seconds = dim_after_values[idx];
		snprintf(number, sizeof(number), "%d", p->dim_seconds);
		helper_run("set", "cornerstone.dim.seconds", number);
		break;
	case OPT_THEME:
		ui_theme_select(c->names[idx], 0);
		helper_run("set", "cornerstone.theme", c->names[idx]);
		break;
	case OPT_DIM_LEVEL:
		p->dim_percent = dim_level_values[idx];
		snprintf(number, sizeof(number), "%d", p->dim_percent);
		helper_run("set", "cornerstone.dim.percent", number);
		break;
	}
}

bool panel_event(struct panel *p, const SDL_Event *ev)
{
	switch (ev->type) {
	case SDL_MOUSEBUTTONDOWN:
		for (int i = 0; i < SL_COUNT; i++) {
			if (p->slider_used[i] && ui_hit(&p->sliders[i].rect, ev->button.x, ev->button.y)) {
				p->active_slider = i;
				drag_slider(p, i, ev->button.x);
				return true;
			}
		}
		if (p->link_used && ui_hit(&p->link.rect, ev->button.x, ev->button.y)) {
			toggle_link(p);
			return true;
		}
		for (int i = 0; i < OPT_COUNT; i++) {
			int dir = p->opt_used[i] ? ui_option_hit(&p->opts[i], ev->button.x, ev->button.y) : 0;

			if (dir) {
				step_option(p, i, dir);
				return true;
			}
		}
		break;
	case SDL_MOUSEMOTION:
		if (p->active_slider >= 0) {
			drag_slider(p, p->active_slider, ev->motion.x);
			return true;
		}
		break;
	case SDL_MOUSEBUTTONUP:
		if (p->active_slider >= 0) {
			commit_slider(p, p->active_slider);
			p->active_slider = -1;
			return true;
		}
		break;
	}
	return false;
}

void panel_draw(const struct panel *p)
{
	for (int i = 0; i < SL_COUNT; i++)
		if (p->slider_used[i])
			ui_slider_draw(&p->sliders[i], p->r);
	if (p->link_used)
		ui_check_draw(&p->link, p->r);
	for (int i = 0; i < OPT_COUNT; i++)
		if (p->opt_used[i])
			ui_option_draw(&p->opts[i], p->r);
}

void panel_free(struct panel *p)
{
	for (int i = 0; i < SL_COUNT; i++)
		ui_label_free(&p->sliders[i].caption);
	ui_label_free(&p->link.caption);
	for (int i = 0; i < OPT_COUNT; i++) {
		ui_label_free(&p->opts[i].caption);
		ui_label_free(&p->opts[i].value);
	}
}
