/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "userapps.h"

#include <ctype.h>
#include <dirent.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>

#include "helper.h"
#include "sysfs.h"
#include "ui.h"

#define APPS_DIR "/storage/.config/cornerstone/apps"
#define EXEC_MAX 512
/* The helper finds this descriptor open for as long as the app runs. */
#define ALIVE_FD 3

extern char **environ;

struct userapp {
	char name[UI_TEXT_MAX];
	char dir[SYSFS_PATH_MAX];
	char exec[EXEC_MAX];
};

static struct userapp list[USERAPPS_MAX];
static int count;
static int selected = -1;

static struct {
	SDL_Renderer *r;
	SDL_Rect area;
	struct ui_label status;
	bool running;
	pid_t pid;
	/* The systemd scope the app runs in. */
	char unit[40];
	/* Tells a wait for the app before this one from the wait for this one. */
	int generation;
} run;

Uint32 userapps_exit_event;

static bool take(char *dst, size_t n, const char *line, const char *key)
{
	size_t len = strlen(key);

	if (strncmp(line, key, len) != 0)
		return false;
	line += len;
	while (*line == ' ' || *line == '\t')
		line++;
	if (*line++ != '=')
		return false;
	while (*line == ' ' || *line == '\t')
		line++;
	snprintf(dst, n, "%s", line);
	return true;
}

static bool load(struct userapp *app, const char *dir)
{
	char path[SYSFS_PATH_MAX + 16];
	char line[EXEC_MAX + 16];
	FILE *f;

	memset(app, 0, sizeof(*app));
	snprintf(app->dir, sizeof(app->dir), "%s", dir);
	snprintf(path, sizeof(path), "%s/app.ini", dir);
	f = fopen(path, "re");
	if (!f)
		return false;
	while (fgets(line, sizeof(line), f)) {
		size_t len = strcspn(line, "\r\n");

		while (len > 0 && isspace((unsigned char)line[len - 1]))
			len--;
		line[len] = '\0';
		if (!take(app->name, sizeof(app->name), line, "name"))
			take(app->exec, sizeof(app->exec), line, "exec");
	}
	fclose(f);
	return app->name[0] && app->exec[0];
}

static int by_name(const void *a, const void *b)
{
	return strcasecmp(((const struct userapp *)a)->name, ((const struct userapp *)b)->name);
}

int userapps_scan(void)
{
	char root[SYSFS_PATH_MAX];
	char dir[SYSFS_PATH_MAX];
	struct dirent *e;
	DIR *d;

	if (run.running)
		return count;
	count = 0;
	selected = -1;
	if (!sysfs_resolve(root, sizeof(root), APPS_DIR) || !(d = opendir(root)))
		return 0;
	while (count < USERAPPS_MAX && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		if (snprintf(dir, sizeof(dir), "%s/%s", root, e->d_name) >= (int)sizeof(dir))
			continue;
		if (load(&list[count], dir))
			count++;
	}
	closedir(d);
	qsort(list, (size_t)count, sizeof(list[0]), by_name);
	return count;
}

const char *userapps_name(int index)
{
	return index >= 0 && index < count ? list[index].name : "";
}

void userapps_select(int index)
{
	selected = index >= 0 && index < count ? index : -1;
}

struct watch {
	int fd;
	int generation;
};

/* The read end reaches its end once every process holding the other end is gone. */
static int wait_for_exit(void *data)
{
	struct watch *w = data;
	SDL_Event ev = { .type = userapps_exit_event };
	char buf[16];

	while (read(w->fd, buf, sizeof(buf)) > 0)
		;
	close(w->fd);
	ev.user.code = w->generation;
	free(w);
	SDL_PushEvent(&ev);
	return 0;
}

static bool start(const struct userapp *app, int width, int height)
{
	SDL_Rect nav = app_nav_rect(width, height);
	char w[16], h[16], nw[16], nh[16];
	char *argv[] = { (char *)helper_path(), "app-run", (char *)app->dir, (char *)app->exec, w, h, nw, nh,
			 run.unit, NULL };
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attr;
	sigset_t defaults;
	struct watch *watch;
	SDL_Thread *t;
	int fds[2];
	int err;

	watch = malloc(sizeof(*watch));
	if (!watch)
		return false;
	if (pipe2(fds, O_CLOEXEC) != 0) {
		free(watch);
		return false;
	}
	/* A name of its own, so stopping the last app can't catch this one. */
	snprintf(run.unit, sizeof(run.unit), "cornerstone-app-%d", ++run.generation);
	snprintf(w, sizeof(w), "%d", width);
	snprintf(h, sizeof(h), "%d", height);
	/* What the Back button hides, counted up from the bottom edge. */
	snprintf(nw, sizeof(nw), "%d", nav.w);
	snprintf(nh, sizeof(nh), "%d", height - nav.y);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, fds[1], ALIVE_FD);
	posix_spawnattr_init(&attr);
	sigemptyset(&defaults);
	sigaddset(&defaults, SIGCHLD);
	posix_spawnattr_setsigdefault(&attr, &defaults);
	/* Its own process group, so stop() reaches the app's children too. */
	posix_spawnattr_setpgroup(&attr, 0);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP);
	err = posix_spawnp(&run.pid, argv[0], &actions, &attr, argv, environ);
	posix_spawnattr_destroy(&attr);
	posix_spawn_file_actions_destroy(&actions);
	close(fds[1]);
	if (err) {
		fprintf(stderr, "%s app-run: %s\n", argv[0], strerror(err));
		close(fds[0]);
		free(watch);
		return false;
	}

	watch->fd = fds[0];
	watch->generation = run.generation;
	t = SDL_CreateThread(wait_for_exit, "userapp", watch);
	if (!t) {
		close(fds[0]);
		free(watch);
		kill(-run.pid, SIGTERM);
		return false;
	}
	SDL_DetachThread(t);
	return true;
}

static void stop(void)
{
	if (!run.running)
		return;
	run.running = false;
	/* A late exit event for this app must not close the next one. */
	run.generation++;
	kill(-run.pid, SIGTERM);
	/* Ends what left the process group as well, where systemd tracks the app. */
	helper_run("app-stop", run.unit, NULL);
}

static void open_app(const struct app_ctx *ctx, const SDL_Rect *area)
{
	int w = 0, h = 0;

	if (!userapps_exit_event)
		userapps_exit_event = SDL_RegisterEvents(1);
	run.r = ctx->r;
	run.area = *area;
	if (selected < 0)
		return;
	SDL_GetRendererOutputSize(ctx->r, &w, &h);
	run.running = start(&list[selected], w, h);
	/* Seen until the app's window covers it, or for good when it has none. */
	ui_label_set_fit(&run.status, ctx->r, ctx->font, ui_muted, area->w,
			 run.running ? list[selected].name : "Can't start this app");
}

/* Returns true when the app has ended, which the drawer takes as its cue to
 * close it. Everything else lands on the app's own window, not here. */
static bool event(const SDL_Event *ev)
{
	if (ev->type != userapps_exit_event || ev->user.code != run.generation || !run.running)
		return false;
	run.running = false;
	return true;
}

static void draw(void)
{
	ui_label_draw_centered(&run.status, run.r, &run.area);
}

static void close_app(void)
{
	stop();
	ui_label_free(&run.status);
}

/* Touches go to the app's window, so Cornerstone can't tell when it is in use. */
static bool awake(void)
{
	return run.running;
}

const struct app_def user_app = {
	.name = "",
	.open = open_app,
	.event = event,
	.draw = draw,
	.close = close_app,
	.awake = awake,
};
