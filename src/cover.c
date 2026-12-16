/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "cover.h"

#ifndef HAVE_PLASMA_WM

bool cover_start(Uint32 event)
{
	(void)event;
	return false;
}

void cover_stop(void)
{
}

#else

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <wayland-client.h>

#include "plasma-window-management-client-protocol.h"

/* 13 is the first with window_with_uuid; every event up to it has a handler below. */
#define WM_VERSION 13

struct window {
	struct org_kde_plasma_window *handle;
	char app_id[64];
	uint32_t state;
	uint32_t pid;
	int32_t x, y, w, h;
	/* KWin has sent everything it knows about the window. */
	bool ready;
	struct wl_list link;
};

/* Classes of the windows Cornerstone opens or starts (see ROCKNIX's dualscreen.js). */
static const char *const ours[] = { "cornerstone", "rocknix-bottom-player", "rocknix-bottom-app" };

static struct wl_display *display;
static struct org_kde_plasma_window_management *management;
static struct wl_list windows;
static SDL_Thread *thread;
static int stop_pipe[2] = { -1, -1 };
static Uint32 cover_event;
static int covered = -1;
static uint32_t self;

static bool is_ours(const struct window *win)
{
	if (win->pid == self)
		return true;
	for (size_t i = 0; i < SDL_arraysize(ours); i++)
		if (!strcmp(win->app_id, ours[i]))
			return true;
	return false;
}

static bool is_main(const struct window *win)
{
	return win->pid == self || !strcmp(win->app_id, "cornerstone");
}

static bool visible(const struct window *win)
{
	return win->ready && win->w > 0 && win->h > 0 &&
	       !(win->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MINIMIZED);
}

static void push(int now)
{
	SDL_Event ev = { 0 };

	if (now == covered)
		return;
	covered = now;
	ev.type = cover_event;
	ev.user.code = now;
	SDL_PushEvent(&ev);
}

/* Cornerstone is kept below every other window, so anything on top of its
 * window's area covers it; no need to follow the stacking order. */
static void report(void)
{
	const struct window *own = NULL, *win;
	int now = 0;

	/* The main window is the larger of Cornerstone's two; the other is Back. */
	wl_list_for_each(win, &windows, link)
		if (visible(win) && is_main(win) && (!own || win->w * win->h > own->w * own->h))
			own = win;
	if (own) {
		wl_list_for_each(win, &windows, link) {
			if (!visible(win) || is_ours(win))
				continue;
			if (win->x < own->x + own->w && win->x + win->w > own->x &&
			    win->y < own->y + own->h && win->y + win->h > own->y) {
				now = 1;
				break;
			}
		}
	}
	push(now);
}

static void on_title(void *data, struct org_kde_plasma_window *handle, const char *title)
{
	(void)data;
	(void)handle;
	(void)title;
}

static void on_app_id(void *data, struct org_kde_plasma_window *handle, const char *app_id)
{
	struct window *win = data;

	(void)handle;
	snprintf(win->app_id, sizeof(win->app_id), "%s", app_id ? app_id : "");
	report();
}

static void on_state(void *data, struct org_kde_plasma_window *handle, uint32_t flags)
{
	struct window *win = data;

	(void)handle;
	win->state = flags;
	report();
}

static void on_desktop(void *data, struct org_kde_plasma_window *handle, int32_t number)
{
	(void)data;
	(void)handle;
	(void)number;
}

static void on_icon_name(void *data, struct org_kde_plasma_window *handle, const char *name)
{
	(void)data;
	(void)handle;
	(void)name;
}

static void on_unmapped(void *data, struct org_kde_plasma_window *handle)
{
	struct window *win = data;

	wl_list_remove(&win->link);
	org_kde_plasma_window_destroy(handle);
	free(win);
	report();
}

static void on_initial_state(void *data, struct org_kde_plasma_window *handle)
{
	struct window *win = data;

	(void)handle;
	win->ready = true;
	report();
}

static void on_parent(void *data, struct org_kde_plasma_window *handle, struct org_kde_plasma_window *parent)
{
	(void)data;
	(void)handle;
	(void)parent;
}

static void on_geometry(void *data, struct org_kde_plasma_window *handle, int32_t x, int32_t y, uint32_t w,
			uint32_t h)
{
	struct window *win = data;

	(void)handle;
	win->x = x;
	win->y = y;
	win->w = (int32_t)w;
	win->h = (int32_t)h;
	report();
}

static void on_icon(void *data, struct org_kde_plasma_window *handle)
{
	(void)data;
	(void)handle;
}

static void on_pid(void *data, struct org_kde_plasma_window *handle, uint32_t pid)
{
	struct window *win = data;

	(void)handle;
	win->pid = pid;
	report();
}

static void on_desktop_name(void *data, struct org_kde_plasma_window *handle, const char *id)
{
	(void)data;
	(void)handle;
	(void)id;
}

static void on_menu(void *data, struct org_kde_plasma_window *handle, const char *service, const char *path)
{
	(void)data;
	(void)handle;
	(void)service;
	(void)path;
}

static const struct org_kde_plasma_window_listener window_listener = {
	.title_changed = on_title,
	.app_id_changed = on_app_id,
	.state_changed = on_state,
	.virtual_desktop_changed = on_desktop,
	.themed_icon_name_changed = on_icon_name,
	.unmapped = on_unmapped,
	.initial_state = on_initial_state,
	.parent_window = on_parent,
	.geometry = on_geometry,
	.icon_changed = on_icon,
	.pid_changed = on_pid,
	.virtual_desktop_entered = on_desktop_name,
	.virtual_desktop_left = on_desktop_name,
	.application_menu = on_menu,
};

static void on_window_uuid(void *data, struct org_kde_plasma_window_management *m, uint32_t id, const char *uuid)
{
	struct window *win = calloc(1, sizeof(*win));

	(void)data;
	(void)id;
	if (!win)
		return;
	win->handle = org_kde_plasma_window_management_get_window_by_uuid(m, uuid);
	org_kde_plasma_window_add_listener(win->handle, &window_listener, win);
	wl_list_insert(&windows, &win->link);
}

static void on_show_desktop(void *data, struct org_kde_plasma_window_management *m, uint32_t state)
{
	(void)data;
	(void)m;
	(void)state;
}

/* The old form of window_with_uuid, which KWin sends as well. */
static void on_window(void *data, struct org_kde_plasma_window_management *m, uint32_t id)
{
	(void)data;
	(void)m;
	(void)id;
}

static void on_stacking(void *data, struct org_kde_plasma_window_management *m, struct wl_array *ids)
{
	(void)data;
	(void)m;
	(void)ids;
}

static void on_stacking_uuid(void *data, struct org_kde_plasma_window_management *m, const char *uuids)
{
	(void)data;
	(void)m;
	(void)uuids;
}

static const struct org_kde_plasma_window_management_listener management_listener = {
	.show_desktop_changed = on_show_desktop,
	.window = on_window,
	.stacking_order_changed = on_stacking,
	.stacking_order_uuid_changed = on_stacking_uuid,
	.window_with_uuid = on_window_uuid,
};

static void on_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
		      uint32_t version)
{
	(void)data;
	if (!management && !strcmp(interface, org_kde_plasma_window_management_interface.name) &&
	    version >= WM_VERSION) {
		management = wl_registry_bind(registry, name, &org_kde_plasma_window_management_interface, WM_VERSION);
		org_kde_plasma_window_management_add_listener(management, &management_listener, NULL);
	}
}

static void on_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = on_global,
	.global_remove = on_global_remove,
};

static int watch(void *data)
{
	struct pollfd fds[2] = { { .fd = wl_display_get_fd(display), .events = POLLIN },
				 { .fd = stop_pipe[0], .events = POLLIN } };

	(void)data;
	for (;;) {
		while (wl_display_prepare_read(display) != 0)
			if (wl_display_dispatch_pending(display) < 0)
				goto lost;
		wl_display_flush(display);
		if (poll(fds, 2, -1) < 0) {
			wl_display_cancel_read(display);
			if (errno == EINTR)
				continue;
			goto lost;
		}
		if (fds[1].revents) {
			wl_display_cancel_read(display);
			return 0;
		}
		if (fds[0].revents & POLLIN) {
			if (wl_display_read_events(display) < 0)
				goto lost;
		} else {
			wl_display_cancel_read(display);
			if (fds[0].revents & (POLLERR | POLLHUP))
				goto lost;
		}
		if (wl_display_dispatch_pending(display) < 0)
			goto lost;
	}
lost:
	/* Never leave the panel thought covered with nobody left to say otherwise. */
	fprintf(stderr, "window list: lost the connection to the compositor\n");
	push(0);
	return 0;
}

bool cover_start(Uint32 event)
{
	struct wl_registry *registry;

	if (!getenv("WAYLAND_DISPLAY") || !(display = wl_display_connect(NULL)))
		return false;
	cover_event = event;
	self = (uint32_t)getpid();
	wl_list_init(&windows);
	registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(display);
	wl_registry_destroy(registry);
	if (!management || pipe2(stop_pipe, O_CLOEXEC) != 0) {
		fprintf(stderr, "window list: not offered by the compositor\n");
		cover_stop();
		return false;
	}
	thread = SDL_CreateThread(watch, "cover", NULL);
	if (!thread) {
		cover_stop();
		return false;
	}
	return true;
}

void cover_stop(void)
{
	struct window *win, *tmp;

	if (thread) {
		if (write(stop_pipe[1], "", 1) < 0)
			perror("window list");
		SDL_WaitThread(thread, NULL);
		thread = NULL;
	}
	for (int i = 0; i < 2; i++) {
		if (stop_pipe[i] >= 0)
			close(stop_pipe[i]);
		stop_pipe[i] = -1;
	}
	if (display) {
		wl_list_for_each_safe(win, tmp, &windows, link) {
			wl_list_remove(&win->link);
			org_kde_plasma_window_destroy(win->handle);
			free(win);
		}
		if (management)
			org_kde_plasma_window_management_destroy(management);
		wl_display_disconnect(display);
	}
	management = NULL;
	display = NULL;
	covered = -1;
}

#endif
