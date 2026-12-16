/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "apps.h"
#include "helper.h"
#include "keyboard.h"
#include "mpv.h"
#include "sysfs.h"
#include "ui.h"

/* yt-dlp is fetched at runtime (cornerstone-helper ytdlp-update), never packaged. */
#define YTDLP "/storage/.config/cornerstone/bin/yt-dlp"
#define OVERLAY "/usr/share/cornerstone/overlay.lua"
#define RESULT_MAX 15
#define QUERY_MAX 80
#define OUTPUT_MAX 16384
#define KEYBOARD_PERCENT 60
#define SLOTS 8

struct result {
	char id[16];
	char title[128];
	char info[96];
};

enum job_kind { JOB_SEARCH, JOB_UPDATE };

/* These outlive the app being closed: the last search is still there on return. */
static struct mpv player;
static char ytdlp[SYSFS_PATH_MAX];
static char query[QUERY_MAX];
static struct result results[RESULT_MAX];
static int result_count;
static int volume = 100;

/* Output of the newest background job, handed over by its thread. */
static SDL_mutex *job_lock;
static Uint32 job_event;
static char *job_output;
static int job_id, job_done_id;

struct job {
	int fd;
	int id;
};

static struct {
	struct app_ctx ctx;
	SDL_Rect area, list;
	int row_h, line_h;
	int scroll;

	struct ui_button box, update, stop;
	struct ui_label status, now;
	struct ui_label titles[SLOTS], infos[SLOTS];
	struct keyboard keyboard;
	bool typing;

	bool busy;
	enum job_kind kind;
	struct mpv_state st;
	int errors_seen;
	bool was_playing;
	char playing[128];
	bool touching, dragged;
	int touch_y;
} view;

static int collect(void *data)
{
	struct job *j = data;
	char *out = helper_read_all(j->fd, OUTPUT_MAX);
	SDL_Event ev = { 0 };

	SDL_LockMutex(job_lock);
	/* A job that was overtaken by a newer one is dropped. */
	if (j->id == job_id) {
		free(job_output);
		job_output = out;
		job_done_id = j->id;
		out = NULL;
	}
	SDL_UnlockMutex(job_lock);
	free(out);
	free(j);
	ev.type = job_event;
	SDL_PushEvent(&ev);
	return 0;
}

static bool start_job(char *const argv[], enum job_kind kind)
{
	struct job *j = malloc(sizeof(*j));
	SDL_Thread *t;
	pid_t pid;

	if (!j)
		return false;
	j->fd = helper_spawn_piped(argv, &pid);
	if (j->fd < 0) {
		free(j);
		return false;
	}
	SDL_LockMutex(job_lock);
	j->id = ++job_id;
	SDL_UnlockMutex(job_lock);
	view.busy = true;
	view.kind = kind;
	t = SDL_CreateThread(collect, "youtube-job", j);
	if (!t) {
		close(j->fd);
		free(j);
		view.busy = false;
		return false;
	}
	SDL_DetachThread(t);
	return true;
}

static bool have_ytdlp(void)
{
	return access(ytdlp, X_OK) == 0;
}

static void set_status(const char *text)
{
	ui_label_set_fit(&view.status, view.ctx.r, view.ctx.font, ui_muted, view.area.w, text);
}

static void show_box(void)
{
	char text[QUERY_MAX + 8];

	if (view.typing)
		snprintf(text, sizeof(text), "%s|", query);
	else
		snprintf(text, sizeof(text), "%s", *query ? query : "Tap to search");
	ui_label_set_fit(&view.box.label, view.ctx.r, view.ctx.font, *query || view.typing ? ui_text : ui_muted,
			 view.box.rect.w - view.area.h / 20, text);
	ui_label_set(&view.update.label, view.ctx.r, view.ctx.font, ui_text, "%s",
		     have_ytdlp() ? "Update" : "Get yt-dlp");
}

static void idle_status(void)
{
	if (!have_ytdlp())
		set_status("Tap Get yt-dlp first (needs network)");
	else if (!result_count)
		set_status(*query ? "No results" : "");
	else
		set_status("");
}

static void set_typing(bool on)
{
	if (view.typing == on)
		return;
	view.typing = on;
	if (on) {
		int h = view.area.h * KEYBOARD_PERCENT / 100;
		SDL_Rect keys = { view.area.x, view.area.y + view.area.h - h, view.area.w, h };

		keyboard_open(&view.keyboard, view.ctx.r, view.ctx.font, &keys);
	} else {
		keyboard_close(&view.keyboard);
	}
	show_box();
}

static void format_duration(const char *field, char *out, size_t n)
{
	int s = atoi(field);

	if (s <= 0)
		out[0] = '\0';
	else if (s >= 3600)
		snprintf(out, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

/* One result per line: id, duration, channel and title, separated by tabs. */
static void take_results(char *text)
{
	char *save = NULL;

	result_count = 0;
	for (char *line = strtok_r(text, "\n", &save); line && result_count < RESULT_MAX;
	     line = strtok_r(NULL, "\n", &save)) {
		struct result *r = &results[result_count];
		char *duration = strchr(line, '\t');
		char *channel = duration ? strchr(duration + 1, '\t') : NULL;
		char *title = channel ? strchr(channel + 1, '\t') : NULL;
		char length[16];

		if (!title)
			continue;
		*duration++ = *channel++ = *title++ = '\0';
		if (!*line || strlen(line) >= sizeof(r->id) || !*title)
			continue;
		strcpy(r->id, line);
		snprintf(r->title, sizeof(r->title), "%s", title);
		format_duration(duration, length, sizeof(length));
		if (strcmp(channel, "NA") == 0)
			channel = "";
		snprintf(r->info, sizeof(r->info), "%s%s%.70s", length, *length && *channel ? "  -  " : "", channel);
		result_count++;
	}
}

static void search(void)
{
	char target[QUERY_MAX + 16];
	char *argv[] = { ytdlp,	 "--flat-playlist", "--no-warnings", "--ignore-config", "--print",
			 "%(id)s\t%(duration)s\t%(channel)s\t%(title)s", target, NULL };

	set_typing(false);
	if (!*query)
		return;
	if (!have_ytdlp()) {
		idle_status();
		return;
	}
	snprintf(target, sizeof(target), "ytsearch%d:%s", RESULT_MAX, query);
	result_count = 0;
	view.scroll = 0;
	set_status(start_job(argv, JOB_SEARCH) ? "Searching..." : "Can't run yt-dlp");
}

static void update_ytdlp(void)
{
	char *argv[] = { (char *)helper_path(), "ytdlp-update", NULL };

	set_status(start_job(argv, JOB_UPDATE) ? "Downloading yt-dlp..." : "Can't run the helper");
}

static void job_finished(void)
{
	char *out = NULL;

	SDL_LockMutex(job_lock);
	if (job_done_id == job_id) {
		out = job_output;
		job_output = NULL;
	}
	SDL_UnlockMutex(job_lock);
	if (!out || !view.busy) {
		free(out);
		return;
	}
	view.busy = false;
	if (view.kind == JOB_SEARCH) {
		take_results(out);
		if (result_count)
			set_status("");
		else
			set_status("No results. If this keeps happening, check the network or tap Update.");
	} else {
		show_box();
		if (strncmp(out, "ok", 2) == 0)
			set_status("yt-dlp is up to date");
		else
			set_status("Couldn't download yt-dlp. Check the network.");
	}
	free(out);
}

static void show_player(void)
{
	char text[160];

	mpv_state(&player, &view.st);
	if (view.st.running && view.st.volume > 0)
		volume = view.st.volume > 100 ? 100 : view.st.volume;
	if (view.st.errors != view.errors_seen) {
		view.errors_seen = view.st.errors;
		set_status("Couldn't play that video. Tap Update to get a newer yt-dlp, then try again.");
	}
	if (view.st.idle) {
		ui_label_free(&view.now);
		/* A video player is heavy to keep around; the next video starts a new one. */
		if (view.was_playing)
			mpv_quit(&player);
		view.was_playing = false;
		return;
	}
	view.was_playing = true;
	snprintf(text, sizeof(text), "%s %.120s", view.st.duration > 0 ? "Playing:" : "Loading:", view.playing);
	ui_label_set_fit(&view.now, view.ctx.r, view.ctx.font, ui_text,
			 view.stop.rect.x - view.area.x - view.area.h / 40, text);
}

static void play(const struct result *r)
{
	const char *screen = getenv("DEVICE_SECOND_SCREEN");
	const char *script = getenv("CORNERSTONE_OVERLAY");
	char overlay[MPV_ARG_LEN], hook[MPV_ARG_LEN], fs_screen[64], vol[24];
	const char *args[MPV_ARGS_MAX + 1] = {
		"--osc=no",
		"--fs",
		"--wayland-app-id=rocknix-bottom-player",
		"--force-window=no",
		/* The v4l2m2m hardware decoder stops giving frames after a seek on the RG DDS
		 * (SM7675), which freezes the picture. 720p H.264 is light work in software. */
		"--hwdec=no",
		/* The panel is 720 lines at most. */
		"--ytdl-format=bestvideo[height<=720][vcodec^=avc1]+bestaudio/best[height<=720]/best",
		overlay,
		hook,
		vol,
	};
	int n = 9;

	snprintf(overlay, sizeof(overlay), "--script=%s", script && *script ? script : OVERLAY);
	snprintf(hook, sizeof(hook), "--script-opts=ytdl_hook-ytdl_path=%s", ytdlp);
	snprintf(vol, sizeof(vol), "--volume=%d", volume);
	if (screen && *screen) {
		snprintf(fs_screen, sizeof(fs_screen), "--fs-screen-name=%s", screen);
		args[n++] = fs_screen;
	}
	args[n] = NULL;

	mpv_start(&player, args);
	if (!mpv_wait(&player, 3000)) {
		set_status("Can't start mpv");
		return;
	}
	snprintf(view.playing, sizeof(view.playing), "%s", r->title);
	mpv_send(&player, "[\"set_property\",\"pause\",false]");
	mpv_send(&player, "[\"loadfile\",\"https://www.youtube.com/watch?v=%s\",\"replace\"]", r->id);
	set_status("");
}

static int max_scroll(void)
{
	int over = result_count * view.row_h - view.list.h;

	return over > 0 ? over : 0;
}

static void youtube_open(const struct app_ctx *ctx, const SDL_Rect *area)
{
	int gap = area->h / 40;
	int unit = area->h / 10;

	if (!job_lock) {
		job_lock = SDL_CreateMutex();
		job_event = SDL_RegisterEvents(1);
	}
	mpv_init(&player, "mpv-video.sock");
	player.touch_event = app_activity_event;
	sysfs_resolve(ytdlp, sizeof(ytdlp), YTDLP);

	memset(&view, 0, sizeof(view));
	view.ctx = *ctx;
	view.area = *area;
	view.line_h = TTF_FontLineSkip(ctx->font);
	view.row_h = view.line_h * 2 + gap;
	view.update.rect = (SDL_Rect){ area->x + area->w - area->w / 4, area->y, area->w / 4, unit };
	view.box.rect = (SDL_Rect){ area->x, area->y, area->w - area->w / 4 - gap, unit };
	view.stop.rect = (SDL_Rect){ area->x + area->w - area->w / 5, area->y + area->h - unit, area->w / 5, unit };
	view.list = (SDL_Rect){ area->x, area->y + unit + view.line_h + gap, area->w, 0 };
	view.list.h = view.stop.rect.y - gap - view.list.y;
	ui_label_set(&view.stop.label, ctx->r, ctx->font, ui_text, "Stop");

	mpv_watch(&player, true);
	mpv_state(&player, &view.st);
	view.errors_seen = view.st.errors;
	show_box();
	idle_status();
	show_player();
}

static bool list_event(const SDL_Event *ev)
{
	int i;

	switch (ev->type) {
	case SDL_MOUSEBUTTONDOWN:
		if (!ui_hit(&view.list, ev->button.x, ev->button.y))
			return false;
		view.touching = true;
		view.dragged = false;
		view.touch_y = ev->button.y;
		return false;
	case SDL_MOUSEMOTION:
		if (!view.touching)
			return false;
		if (!view.dragged && abs(ev->motion.y - view.touch_y) < view.row_h / 4)
			return false;
		view.dragged = true;
		view.scroll -= ev->motion.y - view.touch_y;
		view.touch_y = ev->motion.y;
		if (view.scroll > max_scroll())
			view.scroll = max_scroll();
		if (view.scroll < 0)
			view.scroll = 0;
		return true;
	case SDL_MOUSEBUTTONUP:
		if (!view.touching)
			return false;
		view.touching = false;
		if (view.dragged)
			return false;
		i = (ev->button.y - view.list.y + view.scroll) / view.row_h;
		if (i < 0 || i >= result_count)
			return false;
		play(&results[i]);
		show_player();
		return true;
	}
	return false;
}

static void erase_last(void)
{
	size_t n = strlen(query);

	while (n > 0 && ((unsigned char)query[n - 1] & 0xc0) == 0x80)
		n--;
	if (n > 0)
		n--;
	query[n] = '\0';
}

static bool youtube_event(const SDL_Event *ev)
{
	const char *text = NULL;

	if (ev->type == job_event) {
		job_finished();
		return true;
	}
	if (ev->type == player.event) {
		show_player();
		return true;
	}
	if (view.typing) {
		enum keyboard_result result = keyboard_event(&view.keyboard, ev, &text);

		if (result == KEYBOARD_TEXT && strlen(query) + strlen(text) < sizeof(query))
			strcat(query, text);
		else if (result == KEYBOARD_BACKSPACE)
			erase_last();
		else if (result == KEYBOARD_ENTER)
			search();
		if (result != KEYBOARD_NONE) {
			show_box();
			return true;
		}
		/* Anything outside the keyboard but the search box is ignored while typing. */
		if (ev->type != SDL_MOUSEBUTTONDOWN || !ui_hit(&view.box.rect, ev->button.x, ev->button.y))
			return false;
	}
	if (ev->type == SDL_MOUSEBUTTONDOWN) {
		int x = ev->button.x, y = ev->button.y;

		if (ui_hit(&view.box.rect, x, y)) {
			set_typing(!view.typing);
			return true;
		}
		if (ui_hit(&view.update.rect, x, y) && !view.busy) {
			update_ytdlp();
			return true;
		}
		if (!view.st.idle && ui_hit(&view.stop.rect, x, y)) {
			mpv_send(&player, "[\"stop\"]");
			return true;
		}
	}
	return list_event(ev);
}

static bool youtube_back(void)
{
	if (!view.typing)
		return false;
	set_typing(false);
	return true;
}

static void youtube_draw(void)
{
	SDL_Renderer *r = view.ctx.r;
	int first = view.scroll / view.row_h;
	int pad = view.line_h / 3;

	ui_button_draw(&view.box, r);
	ui_button_draw(&view.update, r);
	if (view.typing) {
		keyboard_draw(&view.keyboard);
		return;
	}
	ui_label_draw(&view.status, r, view.area.x, view.box.rect.y + view.box.rect.h + view.area.h / 80);

	SDL_RenderSetClipRect(r, &view.list);
	for (int i = first; i < result_count && i < first + SLOTS; i++) {
		struct ui_label *title = &view.titles[i % SLOTS], *info = &view.infos[i % SLOTS];
		SDL_Rect row = { view.list.x, view.list.y + i * view.row_h - view.scroll, view.list.w, view.row_h - 2 };

		if (row.y >= view.list.y + view.list.h)
			break;
		ui_fill(r, &row, ui_theme.surface);
		ui_label_set_fit(title, r, view.ctx.font, ui_text, row.w - 2 * pad, results[i].title);
		ui_label_set_fit(info, r, view.ctx.font, ui_muted, row.w - 2 * pad, results[i].info);
		ui_label_draw(title, r, row.x + pad, row.y + (row.h - 2 * view.line_h) / 2);
		ui_label_draw(info, r, row.x + pad, row.y + (row.h - 2 * view.line_h) / 2 + view.line_h);
	}
	SDL_RenderSetClipRect(r, NULL);

	if (!view.st.idle) {
		ui_label_draw(&view.now, r, view.area.x, view.stop.rect.y + (view.stop.rect.h - view.now.h) / 2);
		ui_button_draw(&view.stop, r);
	}
}

static void youtube_close(void)
{
	/* A video goes on playing; with nothing loaded mpv quits. */
	mpv_watch(&player, false);
	if (view.typing)
		keyboard_close(&view.keyboard);
	view.typing = false;
	view.busy = false;
	for (int i = 0; i < SLOTS; i++) {
		ui_label_free(&view.titles[i]);
		ui_label_free(&view.infos[i]);
	}
	ui_label_free(&view.box.label);
	ui_label_free(&view.update.label);
	ui_label_free(&view.stop.label);
	ui_label_free(&view.status);
	ui_label_free(&view.now);
}

static void youtube_stop(void)
{
	mpv_quit(&player);
}

static void youtube_shutdown(void)
{
	youtube_stop();
	if (job_lock) {
		SDL_LockMutex(job_lock);
		free(job_output);
		job_output = NULL;
		/* A job still running finds a newer id and drops its output. */
		job_id++;
		SDL_UnlockMutex(job_lock);
	}
}

/* The screen stays lit while a video is actually playing. */
static bool youtube_awake(void)
{
	struct mpv_state st;

	if (!player.lock)
		return false;
	mpv_state(&player, &st);
	return st.running && !st.idle && !st.paused;
}

const struct app_def youtube_app = {
	.name = "YouTube",
	.open = youtube_open,
	.event = youtube_event,
	.draw = youtube_draw,
	.close = youtube_close,
	.back = youtube_back,
	.shutdown = youtube_shutdown,
	.stop = youtube_stop,
	.awake = youtube_awake,
};
