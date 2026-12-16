/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <SDL.h>
#include <SDL_ttf.h>

#include "backlight.h"
#include "cover.h"
#include "drawer.h"
#include "helper.h"
#include "metrics.h"
#include "panel.h"
#include "sysfs.h"
#include "ui.h"
#include "userapps.h"

#define APP_ID "cornerstone"
#define POLL_MS 1000

enum { STAT_CPU, STAT_SYSTEM, STAT_COUNT };

struct app {
	SDL_Window *window;
	SDL_Renderer *renderer;
	TTF_Font *font_big;
	TTF_Font *font_small;
	int w, h;

	struct metrics metrics;
	struct backlight backlight;
	struct panel panel;
	bool panel_ready;

	struct ui_label clock;
	struct ui_label stats[STAT_COUNT];
	struct ui_label battery;
	/* Opens the app drawer from the home screen, and steps back out of it. */
	struct ui_button nav;
	struct drawer drawer;
	/* The Back button as a window of its own, kept above a user app that has the
	 * whole panel. Same class as the main window; KWin tells them apart by title. */
	SDL_Window *notch;
	SDL_Renderer *notch_renderer;
	struct ui_label notch_label;
	bool notch_pressed;

	Uint64 last_input;
	Uint64 next_poll;
	bool hidden;
	/* Another program's window lies on the panel, e.g. a dual-screen game's. */
	bool covered;
	Uint32 cover_event;
	bool dirty;
	const char *screenshot;
};

static const char *find_font(void)
{
	static const char *const candidates[] = {
		"/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
		"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
		"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
		"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
	};
	const char *env = getenv("CORNERSTONE_FONT");

	if (env && *env)
		return env;
	for (size_t i = 0; i < SDL_arraysize(candidates); i++)
		if (access(candidates[i], R_OK) == 0)
			return candidates[i];
	return NULL;
}

static int margin(const struct app *a)
{
	return a->h / 30;
}

static int top_height(const struct app *a)
{
	return a->h / 7;
}

static void layout(struct app *a)
{
	int m = margin(a);
	int top = top_height(a) + 2 * m;
	SDL_Rect body, app_body;

	a->nav.rect = app_nav_rect(a->w, a->h);
	body = (SDL_Rect){ m, top, a->w - 2 * m, a->nav.rect.y - m - top };
	app_body = (SDL_Rect){ m, m, a->w - 2 * m, a->nav.rect.y - 2 * m };
	panel_layout(&a->panel, &body);
	drawer_layout(&a->drawer, &body, &app_body);
}

static int append(char *buf, size_t n, int len, const char *fmt, int value)
{
	if (value < 0 || len < 0 || (size_t)len >= n)
		return len;
	return len + snprintf(buf + len, n - len, fmt, value);
}

static void refresh(struct app *a)
{
	const struct metrics *m = &a->metrics;
	char buf[UI_TEXT_MAX];
	time_t now = time(NULL);
	struct tm tm;
	bool changed = false;
	int len;

	metrics_poll(&a->metrics);
	changed |= panel_sync(&a->panel);

	/* After panel_sync(), which reloads the settings the clock format comes from. */
	localtime_r(&now, &tm);
	strftime(buf, sizeof(buf), a->panel.settings.clock12 ? "%I:%M %p" : "%H:%M", &tm);
	changed |= ui_label_set(&a->clock, a->renderer, a->font_big, ui_text, "%s", buf[0] == '0' && a->panel.settings.clock12 ? buf + 1 : buf);

	len = snprintf(buf, sizeof(buf), "CPU");
	len = append(buf, sizeof(buf), len, " %d%%", m->cpu_percent);
	len = append(buf, sizeof(buf), len, "  %d MHz", m->cpu_mhz);
	len = append(buf, sizeof(buf), len, "   GPU %d MHz", m->gpu_mhz);
	buf[len] = '\0';
	changed |= ui_label_set(&a->stats[STAT_CPU], a->renderer, a->font_small, ui_muted, "%s", buf);

	len = append(buf, sizeof(buf), 0, "%d\xc2\xb0""C", m->temp_c);
	len = append(buf, sizeof(buf), len, "   Battery %d%%", m->battery_percent);
	buf[len] = '\0';
	changed |= ui_label_set(&a->stats[STAT_SYSTEM], a->renderer, a->font_small, ui_muted, "%s", buf);

	buf[append(buf, sizeof(buf), 0, "Battery %d%%", m->battery_percent)] = '\0';
	changed |= ui_label_set(&a->battery, a->renderer, a->font_small, ui_muted, "%s", buf);

	if (changed)
		a->dirty = true;
}

static void save_screenshot(struct app *a)
{
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, a->w, a->h, 32, SDL_PIXELFORMAT_ARGB8888);

	if (!s)
		return;
	if (SDL_RenderReadPixels(a->renderer, NULL, s->format->format, s->pixels, s->pitch) == 0)
		SDL_SaveBMP(s, a->screenshot);
	SDL_FreeSurface(s);
}

static void draw(struct app *a)
{
	SDL_Renderer *r = a->renderer;
	int m = margin(a);
	int y = m;

	SDL_SetRenderDrawColor(r, ui_theme.bg.r, ui_theme.bg.g, ui_theme.bg.b, 0xff);
	SDL_RenderClear(r);

	/* An open app takes the clock bar's space; a dimmed panel always shows the clock. */
	if (a->backlight.dimmed || !a->drawer.active)
		ui_label_draw(&a->clock, r, m, m + (top_height(a) - a->clock.h) / 2);
	if (a->backlight.dimmed) {
		/* Dimmed: only the clock and battery stay on screen. */
		ui_label_draw(&a->battery, r, a->w - m - a->battery.w, y);
	} else {
		for (int i = 0; i < STAT_COUNT && !a->drawer.active; i++) {
			ui_label_draw(&a->stats[i], r, a->w - m - a->stats[i].w, y);
			y += top_height(a) / STAT_COUNT;
		}
		if (a->drawer.open)
			drawer_draw(&a->drawer);
		else
			panel_draw(&a->panel);
		ui_button_draw(&a->nav, r);
	}

	if (a->screenshot)
		save_screenshot(a);
	SDL_RenderPresent(r);
	a->dirty = false;
}

/* Returns true when the touch only woke the panel and must not reach the UI. */
static bool note_input(struct app *a)
{
	a->last_input = SDL_GetTicks64();
	if (!a->backlight.dimmed)
		return false;
	backlight_restore(&a->backlight);
	a->next_poll = 0;
	a->dirty = true;
	return true;
}

static bool view_event(struct app *a, const SDL_Event *ev)
{
	return a->drawer.open ? drawer_event(&a->drawer, ev) : panel_event(&a->panel, ev);
}

static void navigate(struct app *a)
{
	if (a->drawer.open)
		drawer_back(&a->drawer);
	else
		drawer_show(&a->drawer);
	ui_label_set(&a->nav.label, a->renderer, a->font_small, ui_text, a->drawer.open ? "Back" : "Apps");
}

/* A game that takes the bottom screen gets it lit and to itself. Cornerstone stops
 * what plays, goes back to the home screen and waits, without dimming, until the
 * panel is free again; the idle timer then starts over. */
static void set_covered(struct app *a, bool covered)
{
	if (covered == a->covered)
		return;
	a->covered = covered;
	if (covered) {
		backlight_restore(&a->backlight);
		drawer_reset(&a->drawer);
		ui_label_set(&a->nav.label, a->renderer, a->font_small, ui_text, "Apps");
		/* The touches that would end them now go to the game. */
		a->nav.pressed = false;
		a->panel.active_slider = -1;
	}
	a->last_input = SDL_GetTicks64();
	a->next_poll = 0;
	a->dirty = true;
}

static void notch_draw(struct app *a)
{
	SDL_Renderer *r = a->notch_renderer;
	SDL_Color c = a->notch_pressed ? ui_theme.raised : ui_theme.surface;
	SDL_Rect all = { 0 };

	SDL_GetRendererOutputSize(r, &all.w, &all.h);
	SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 0xff);
	SDL_RenderClear(r);
	ui_label_draw_centered(&a->notch_label, r, &all);
	SDL_RenderPresent(r);
}

static void notch_close(struct app *a)
{
	ui_label_free(&a->notch_label);
	if (a->notch_renderer)
		SDL_DestroyRenderer(a->notch_renderer);
	if (a->notch)
		SDL_DestroyWindow(a->notch);
	a->notch_renderer = NULL;
	a->notch = NULL;
	a->notch_pressed = false;
}

/* Shows the notch while a user app is open and takes it away afterwards. */
static void notch_sync(struct app *a)
{
	bool want = a->drawer.active == &user_app;

	if (!want && a->notch)
		notch_close(a);
	if (!want || a->notch)
		return;
	a->notch = SDL_CreateWindow("Cornerstone Back", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
				    a->nav.rect.w, a->nav.rect.h, SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP);
	/* A small picture that changes on a touch; not worth a second GL context. */
	if (a->notch)
		a->notch_renderer = SDL_CreateRenderer(a->notch, -1, SDL_RENDERER_SOFTWARE);
	if (!a->notch_renderer) {
		fprintf(stderr, "back button window: %s\n", SDL_GetError());
		notch_close(a);
		return;
	}
	ui_label_set(&a->notch_label, a->notch_renderer, a->font_small, ui_text, "Back");
	notch_draw(a);
}

static void notch_event(struct app *a, const SDL_Event *ev)
{
	switch (ev->type) {
	case SDL_WINDOWEVENT:
		if (ev->window.event == SDL_WINDOWEVENT_EXPOSED || ev->window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
			notch_draw(a);
		break;
	case SDL_MOUSEBUTTONDOWN:
		a->last_input = SDL_GetTicks64();
		a->notch_pressed = true;
		notch_draw(a);
		break;
	case SDL_MOUSEBUTTONUP:
		if (!a->notch_pressed)
			break;
		/* Closes the app; notch_sync() then takes this window away. */
		navigate(a);
		a->dirty = true;
		break;
	}
}

/* 0 for events that don't belong to a window. */
static Uint32 event_window(const SDL_Event *ev)
{
	switch (ev->type) {
	case SDL_WINDOWEVENT:
		return ev->window.windowID;
	case SDL_MOUSEBUTTONDOWN:
	case SDL_MOUSEBUTTONUP:
		return ev->button.windowID;
	case SDL_MOUSEMOTION:
		return ev->motion.windowID;
	default:
		return 0;
	}
}

static bool handle_event(struct app *a, const SDL_Event *ev)
{
	Uint32 window = event_window(ev);

	if (window && window != SDL_GetWindowID(a->window)) {
		/* The notch, or what was still on its way to it when it closed. */
		if (a->notch && window == SDL_GetWindowID(a->notch))
			notch_event(a, ev);
		return true;
	}
	switch (ev->type) {
	case SDL_QUIT:
		return false;
	case SDL_WINDOWEVENT:
		switch (ev->window.event) {
		case SDL_WINDOWEVENT_HIDDEN:
		case SDL_WINDOWEVENT_MINIMIZED:
			a->hidden = true;
			break;
		case SDL_WINDOWEVENT_SHOWN:
		case SDL_WINDOWEVENT_RESTORED:
			a->hidden = false;
			a->next_poll = 0;
			a->dirty = true;
			break;
		case SDL_WINDOWEVENT_EXPOSED:
			a->dirty = true;
			break;
		case SDL_WINDOWEVENT_SIZE_CHANGED:
			SDL_GetRendererOutputSize(a->renderer, &a->w, &a->h);
			layout(a);
			a->dirty = true;
			break;
		}
		break;
	case SDL_RENDER_TARGETS_RESET:
	case SDL_RENDER_DEVICE_RESET:
		a->dirty = true;
		break;
	/* SDL turns touches into mouse events, so one path serves the device and the host. */
	case SDL_MOUSEBUTTONDOWN:
		if (note_input(a))
			break;
		if (ui_hit(&a->nav.rect, ev->button.x, ev->button.y)) {
			a->nav.pressed = true;
			a->dirty = true;
		} else if (view_event(a, ev)) {
			a->dirty = true;
		}
		break;
	case SDL_MOUSEBUTTONUP:
		a->last_input = SDL_GetTicks64();
		if (a->nav.pressed) {
			a->nav.pressed = false;
			a->dirty = true;
			if (ui_hit(&a->nav.rect, ev->button.x, ev->button.y))
				navigate(a);
		} else if (view_event(a, ev)) {
			a->dirty = true;
		}
		break;
	case SDL_MOUSEMOTION:
		if (!ev->motion.state)
			break;
		a->last_input = SDL_GetTicks64();
		if (view_event(a, ev))
			a->dirty = true;
		break;
	default:
		if (ev->type == a->cover_event) {
			set_covered(a, ev->user.code);
			break;
		}
		if (ev->type == app_activity_event) {
			note_input(a);
			break;
		}
		/* Apps register their own event types for work finished in the background. */
		if (ev->type >= SDL_USEREVENT && view_event(a, ev))
			a->dirty = true;
		break;
	}
	return true;
}

static Uint64 idle_ms(const struct app *a)
{
	return (Uint64)a->panel.dim_seconds * 1000;
}

static int wait_ms(const struct app *a, Uint64 now)
{
	Uint64 wake = a->next_poll;

	/* Covered: nothing to show or dim until the panel is free again. */
	if (a->hidden || (a->covered && !a->dirty))
		return -1;
	if (!a->covered && !a->backlight.dimmed && a->backlight.present && idle_ms(a) && a->last_input + idle_ms(a) < wake)
		wake = a->last_input + idle_ms(a);
	return wake > now ? (int)(wake - now) : 0;
}

/* While dimmed only the clock matters, so sleep until the minute changes. */
static Uint64 poll_interval(const struct app *a)
{
	if (!a->backlight.dimmed)
		return POLL_MS;
	return (Uint64)(60 - time(NULL) % 60) * 1000;
}

static void run(struct app *a)
{
	SDL_Event ev;

	for (;;) {
		Uint64 now = SDL_GetTicks64();

		if (SDL_WaitEventTimeout(&ev, wait_ms(a, now))) {
			do {
				if (!handle_event(a, &ev))
					return;
			} while (SDL_PollEvent(&ev));
		}

		notch_sync(a);
		now = SDL_GetTicks64();
		if (drawer_awake())
			a->last_input = now;
		if (!a->covered && idle_ms(a) && a->panel.active_slider < 0 && now - a->last_input >= idle_ms(a) &&
		    !a->backlight.dimmed) {
			backlight_dim(&a->backlight, a->panel.dim_percent);
			if (a->backlight.dimmed) {
				a->next_poll = 0;
				a->dirty = true;
			}
		}
		if (a->hidden)
			continue;
		if (!a->covered && now >= a->next_poll) {
			refresh(a);
			a->next_poll = now + poll_interval(a);
		}
		if (a->dirty)
			draw(a);
	}
}

static void cleanup(struct app *a)
{
	cover_stop();
	backlight_restore(&a->backlight);
	notch_close(a);
	if (a->panel_ready) {
		drawer_free(&a->drawer);
		panel_free(&a->panel);
		ui_free();
	}
	ui_label_free(&a->clock);
	ui_label_free(&a->battery);
	for (int i = 0; i < STAT_COUNT; i++)
		ui_label_free(&a->stats[i]);
	ui_label_free(&a->nav.label);
	if (a->font_big)
		TTF_CloseFont(a->font_big);
	if (a->font_small)
		TTF_CloseFont(a->font_small);
	if (a->renderer)
		SDL_DestroyRenderer(a->renderer);
	if (a->window)
		SDL_DestroyWindow(a->window);
	if (TTF_WasInit())
		TTF_Quit();
	SDL_Quit();
}

static bool init(struct app *a, int win_w, int win_h)
{
	const char *font;
	Uint32 flags = SDL_WINDOW_ALLOW_HIGHDPI;

	setenv("SDL_VIDEO_WAYLAND_WMCLASS", APP_ID, 0);
	setenv("SDL_VIDEO_X11_WMCLASS", APP_ID, 0);
	/* Never pull the game out of fullscreen or stop it compositing directly. */
	SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");

	if (SDL_Init(SDL_INIT_VIDEO) != 0) {
		fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
		return false;
	}
	SDL_EnableScreenSaver();
	/* SDL starts with text input on, which would ask the compositor for its keyboard. */
	SDL_StopTextInput();
	if (TTF_Init() != 0) {
		fprintf(stderr, "TTF_Init: %s\n", TTF_GetError());
		return false;
	}

	if (win_w > 0)
		flags |= SDL_WINDOW_RESIZABLE;
	else
		flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
	a->window = SDL_CreateWindow("Cornerstone", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
				     win_w > 0 ? win_w : 640, win_w > 0 ? win_h : 480, flags);
	if (!a->window) {
		fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
		return false;
	}
	a->renderer = SDL_CreateRenderer(a->window, -1, 0);
	if (!a->renderer) {
		fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
		return false;
	}
	SDL_GetRendererOutputSize(a->renderer, &a->w, &a->h);

	font = find_font();
	if (!font) {
		fprintf(stderr, "no font found; set CORNERSTONE_FONT\n");
		return false;
	}
	a->font_big = TTF_OpenFont(font, a->h / 9);
	a->font_small = TTF_OpenFont(font, a->h / 20);
	if (!a->font_big || !a->font_small) {
		fprintf(stderr, "TTF_OpenFont(%s): %s\n", font, TTF_GetError());
		return false;
	}

	ui_theme_select(getenv("CORNERSTONE_THEME"), a->h / 20);
	sysfs_init();
	helper_init();
	metrics_init(&a->metrics);
	backlight_init(&a->backlight, getenv("DEVICE_SECOND_SCREEN_BACKLIGHT"));
	panel_init(&a->panel, a->renderer, a->font_small, &a->metrics, &a->backlight);
	drawer_init(&a->drawer, &(struct app_ctx){ a->renderer, a->font_small, a->font_big });
	a->panel_ready = true;
	a->cover_event = SDL_RegisterEvents(1);
	if (a->cover_event != (Uint32)-1 && !cover_start(a->cover_event))
		a->cover_event = 0;

	layout(a);
	ui_label_set(&a->nav.label, a->renderer, a->font_small, ui_text, "Apps");
	a->last_input = SDL_GetTicks64();
	a->dirty = true;
	return true;
}

static void usage(const char *argv0)
{
	fprintf(stderr,
		"usage: %s [--size WxH] [--screenshot FILE.bmp]\n"
		"  --size WxH         run in a window instead of fullscreen (host testing)\n"
		"  --screenshot FILE  save every drawn frame to this BMP (host testing)\n"
		"environment:\n"
		"  DEVICE_SECOND_SCREEN_BACKLIGHT  bottom panel backlight (set by ROCKNIX)\n"
		"  GPU_FREQ, DEVICE_HAS_FAN        GPU devfreq directory and fan flag (set by ROCKNIX)\n"
		"  CORNERSTONE_SYSROOT             prefix for /proc, /sys and /storage reads\n"
		"  CORNERSTONE_HELPER              helper script to run instead of cornerstone-helper\n"
		"  CORNERSTONE_FONT                TTF file to use\n",
		argv0);
}

int main(int argc, char **argv)
{
	struct app a = { 0 };
	int win_w = 0, win_h = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--size") && i + 1 < argc) {
			if (sscanf(argv[++i], "%dx%d", &win_w, &win_h) != 2 || win_w <= 0 || win_h <= 0) {
				usage(argv[0]);
				return 2;
			}
		} else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) {
			a.screenshot = argv[++i];
		} else {
			usage(argv[0]);
			return 2;
		}
	}

	int rc = 1;
	if (init(&a, win_w, win_h)) {
		run(&a);
		rc = 0;
	}
	cleanup(&a);
	return rc;
}
