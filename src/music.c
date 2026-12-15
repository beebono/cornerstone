/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "apps.h"
#include "mpv.h"
#include "sysfs.h"
#include "ui.h"

#define MUSIC_ROOT "/storage/roms/music"
/* Most entries shown for one folder, and most tracks queued from it. */
#define ENTRY_MAX 500
#define NAME_MAX_LEN 256
/* Row labels are kept only for what is on screen. */
#define SLOTS 16

struct entry {
	char name[NAME_MAX_LEN];
	bool dir;
};

static const char *const audio_ext[] = { "mp3", "flac", "ogg", "oga", "opus", "m4a", "aac", "wav", "wma", "aiff", "mka" };

/* These outlive the app being closed, so music keeps playing and the folder is remembered. */
static struct mpv player;
static char root[SYSFS_PATH_MAX];
static char cwd[MPV_PATH_MAX];
static int volume = 100;
static bool shuffle;
enum { REPEAT_OFF, REPEAT_LIST, REPEAT_SONG, REPEAT_COUNT };
static int repeat;
static const char *const repeat_names[REPEAT_COUNT] = { "Repeat", "Repeat all", "Repeat one" };

static struct {
	struct app_ctx ctx;
	SDL_Rect area, list, bar;
	int row_h, line_h;

	struct entry *entries;
	int count;
	int scroll;
	struct ui_label rows[SLOTS];
	struct ui_label folder, enter, empty, title, time;
	char title_text[MPV_TITLE_MAX];

	struct ui_button prev, play, next, stop, shuffle, repeat;
	struct ui_slider vol;

	struct mpv_state st;
	bool failed;
	/* A touch in the list: a drag scrolls, a tap opens the row. */
	bool touching, dragged;
	int touch_y;
	bool seeking, setting_volume;
	double seek_to;
} view;

static bool is_audio(const char *name)
{
	const char *dot = strrchr(name, '.');

	for (size_t i = 0; dot && i < SDL_arraysize(audio_ext); i++)
		if (strcasecmp(dot + 1, audio_ext[i]) == 0)
			return true;
	return false;
}

static int by_name(const void *a, const void *b)
{
	const struct entry *x = a, *y = b;

	if (x->dir != y->dir)
		return x->dir ? -1 : 1;
	return strcasecmp(x->name, y->name);
}

static bool entry_path(const struct entry *e, char *out, size_t n)
{
	return (size_t)snprintf(out, n, "%s/%s", cwd, e->name) < n;
}

static void load_folder(void)
{
	const char *shown = cwd + strlen(root);
	char path[MPV_PATH_MAX];
	struct dirent *d;
	struct stat st;
	DIR *dir = opendir(cwd);

	view.count = 0;
	view.scroll = 0;
	while (dir && view.count < ENTRY_MAX && (d = readdir(dir))) {
		struct entry *e = &view.entries[view.count];

		if (d->d_name[0] == '.' || strlen(d->d_name) >= sizeof(e->name))
			continue;
		snprintf(e->name, sizeof(e->name), "%s", d->d_name);
		if (!entry_path(e, path, sizeof(path)) || stat(path, &st) != 0)
			continue;
		e->dir = S_ISDIR(st.st_mode);
		if (e->dir || is_audio(e->name))
			view.count++;
	}
	if (dir)
		closedir(dir);
	qsort(view.entries, (size_t)view.count, sizeof(*view.entries), by_name);

	snprintf(path, sizeof(path), "Music%s", shown);
	ui_label_set_fit(&view.folder, view.ctx.r, view.ctx.font, ui_muted,
			 view.shuffle.rect.x - view.area.x - view.area.h / 40, path);
	ui_label_set(&view.empty, view.ctx.r, view.ctx.font, ui_muted, "%s",
		     *shown ? "No music in this folder" : "Put music in " MUSIC_ROOT);
}

static void format_time(double seconds, char *out, size_t n)
{
	/* Capped so the result always fits a short label. */
	int s = seconds > 0 ? (seconds < 359999 ? (int)seconds : 359999) : 0;

	if (s >= 3600)
		snprintf(out, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

/* Brings the labels in line with what mpv last reported. */
static void show_state(void)
{
	SDL_Renderer *r = view.ctx.r;
	char pos[16], total[16];
	const char *title;

	mpv_state(&player, &view.st);
	if (view.st.running)
		view.failed = false;
	if (!view.setting_volume && view.st.running)
		view.vol.value = volume = view.st.volume > 100 ? 100 : view.st.volume;

	title = view.failed ? "Can't start mpv" : view.st.idle ? "Nothing playing" : view.st.title;
	format_time(view.seeking ? view.seek_to : view.st.pos, pos, sizeof(pos));
	format_time(view.st.duration, total, sizeof(total));
	if (view.st.idle)
		ui_label_set(&view.time, r, view.ctx.font, ui_muted, "%s", "");
	else
		ui_label_set(&view.time, r, view.ctx.font, ui_muted, "%s / %s", pos, total);
	/* The title gets what the time leaves; ui_label_set_fit() skips the work when nothing changed. */
	if (strcmp(title, view.title_text) != 0 || !view.title.tex) {
		snprintf(view.title_text, sizeof(view.title_text), "%s", title);
		ui_label_set_fit(&view.title, r, view.ctx.font, ui_text, view.area.w * 3 / 4, title);
	}
	ui_label_set(&view.play.label, r, view.ctx.font, ui_text, "%s",
		     view.st.idle || view.st.paused ? "Play" : "Pause");
	ui_label_set(&view.vol.caption, r, view.ctx.font, ui_muted, "Volume %d%%", view.vol.value);
}

static void start_player(void)
{
	char vol[24];
	const char *const args[] = { "--no-config", "--no-video", "--audio-display=no", vol, NULL };

	snprintf(vol, sizeof(vol), "--volume=%d", volume);
	mpv_start(&player, args);
}

/* mpv does the repeating itself; a fresh mpv has to be told again. */
static void send_modes(void)
{
	mpv_send(&player, "[\"set_property\",\"loop-playlist\",\"%s\"]", repeat == REPEAT_LIST ? "inf" : "no");
	mpv_send(&player, "[\"set_property\",\"loop-file\",\"%s\"]", repeat == REPEAT_SONG ? "inf" : "no");
	mpv_shuffle(&player, shuffle);
}

static void show_modes(void)
{
	view.shuffle.pressed = shuffle;
	view.repeat.pressed = repeat != REPEAT_OFF;
	ui_label_set(&view.repeat.label, view.ctx.r, view.ctx.font, ui_text, "%s", repeat_names[repeat]);
}

/* Queues every track of the open folder and starts at entry `at`. */
static void play_from(int at)
{
	char path[MPV_PATH_MAX], quoted[MPV_PATH_MAX * 2];
	int index = 0, queued = 0;

	start_player();
	if (!mpv_wait(&player, 3000)) {
		view.failed = true;
		return;
	}
	mpv_send(&player, "[\"stop\"]");
	send_modes();
	for (int i = 0; i < view.count; i++) {
		if (view.entries[i].dir || !entry_path(&view.entries[i], path, sizeof(path)))
			continue;
		if (i == at)
			index = queued;
		mpv_quote(quoted, sizeof(quoted), path);
		mpv_send(&player, "[\"loadfile\",%s,\"append\"]", quoted);
		queued++;
	}
	if (!queued)
		return;
	mpv_send(&player, "[\"set_property\",\"pause\",false]");
	mpv_send(&player, "[\"playlist-play-index\",%d]", index);
}

static int first_track(void)
{
	for (int i = 0; i < view.count; i++)
		if (!view.entries[i].dir)
			return i;
	return -1;
}

static void enter_folder(const struct entry *e)
{
	char path[MPV_PATH_MAX];

	if (!entry_path(e, path, sizeof(path)))
		return;
	strcpy(cwd, path);
	load_folder();
}

static int max_scroll(void)
{
	int over = view.count * view.row_h - view.list.h;

	return over > 0 ? over : 0;
}

static void music_open(const struct app_ctx *ctx, const SDL_Rect *area)
{
	int gap = area->h / 40;
	int unit = area->h / 10;
	int btn_w = area->w / 6;
	int y;
	struct stat st;

	mpv_init(&player, "mpv-music.sock");
	sysfs_resolve(root, sizeof(root), MUSIC_ROOT);
	if (strncmp(cwd, root, strlen(root)) != 0 || stat(cwd, &st) != 0 || !S_ISDIR(st.st_mode))
		snprintf(cwd, sizeof(cwd), "%s", root);

	memset(&view, 0, sizeof(view));
	view.ctx = *ctx;
	view.area = *area;
	view.line_h = TTF_FontLineSkip(ctx->font);
	view.row_h = area->h / 11;
	/* Title bar: the folder on the left, Shuffle and Repeat on the right. */
	view.repeat.rect = (SDL_Rect){ area->x + area->w - area->w / 4, area->y, area->w / 4, view.row_h };
	view.shuffle.rect = (SDL_Rect){ view.repeat.rect.x - gap - area->w / 5, area->y, area->w / 5, view.row_h };
	ui_label_set(&view.shuffle.label, ctx->r, ctx->font, ui_text, "Shuffle");
	show_modes();

	/* From the bottom up: buttons, seek bar, title line; the list gets the rest. */
	y = area->y + area->h - unit;
	view.prev.rect = (SDL_Rect){ area->x, y, btn_w - gap, unit };
	view.play.rect = (SDL_Rect){ area->x + btn_w, y, btn_w - gap, unit };
	view.next.rect = (SDL_Rect){ area->x + 2 * btn_w, y, btn_w - gap, unit };
	view.stop.rect = (SDL_Rect){ area->x + 3 * btn_w, y, btn_w - gap, unit };
	view.vol.rect = (SDL_Rect){ area->x + 4 * btn_w + gap, y, area->w - 4 * btn_w - gap, unit };
	view.vol.value = volume;
	y -= gap + unit / 2;
	view.bar = (SDL_Rect){ area->x, y, area->w, unit / 2 };
	y -= gap / 2 + view.line_h;
	view.list = (SDL_Rect){ area->x, area->y + view.row_h + gap / 2, area->w, 0 };
	view.list.h = y - gap - view.list.y;

	ui_label_set(&view.prev.label, ctx->r, ctx->font, ui_text, "Prev");
	ui_label_set(&view.next.label, ctx->r, ctx->font, ui_text, "Next");
	ui_label_set(&view.stop.label, ctx->r, ctx->font, ui_text, "Stop");
	ui_label_set(&view.enter, ctx->r, ctx->font, ui_muted, ">");

	view.entries = calloc(ENTRY_MAX, sizeof(*view.entries));
	if (view.entries)
		load_folder();
	mpv_watch(&player, true);
	start_player();
	show_state();
}

static void tap_row(int y)
{
	int i = (y - view.list.y + view.scroll) / view.row_h;

	if (i < 0 || i >= view.count)
		return;
	if (view.entries[i].dir)
		enter_folder(&view.entries[i]);
	else
		play_from(i);
}

static double seek_at(int x)
{
	double f = (double)(x - view.bar.x) / view.bar.w;

	return view.st.duration * (f < 0 ? 0 : f > 1 ? 1 : f);
}

static bool music_event(const SDL_Event *ev)
{
	int x, y;

	if (ev->type == player.event) {
		show_state();
		return true;
	}
	switch (ev->type) {
	case SDL_MOUSEBUTTONDOWN:
		x = ev->button.x;
		y = ev->button.y;
		if (ui_hit(&view.list, x, y)) {
			view.touching = true;
			view.dragged = false;
			view.touch_y = y;
			return false;
		}
		if (ui_hit(&view.bar, x, y) && !view.st.idle && view.st.duration > 0) {
			view.seeking = true;
			view.seek_to = seek_at(x);
		} else if (ui_hit(&view.vol.rect, x, y)) {
			view.setting_volume = true;
			view.vol.value = volume = ui_slider_value_at(&view.vol, x);
			mpv_send(&player, "[\"set_property\",\"volume\",%d]", volume);
		} else if (ui_hit(&view.play.rect, x, y)) {
			if (view.st.idle && first_track() >= 0)
				play_from(first_track());
			else
				mpv_send(&player, "[\"cycle\",\"pause\"]");
		} else if (ui_hit(&view.prev.rect, x, y)) {
			mpv_send(&player, "[\"playlist-prev\"]");
		} else if (ui_hit(&view.next.rect, x, y)) {
			mpv_send(&player, "[\"playlist-next\"]");
		} else if (ui_hit(&view.stop.rect, x, y)) {
			mpv_send(&player, "[\"stop\"]");
		} else if (ui_hit(&view.shuffle.rect, x, y)) {
			shuffle = !shuffle;
			send_modes();
			show_modes();
		} else if (ui_hit(&view.repeat.rect, x, y)) {
			repeat = (repeat + 1) % REPEAT_COUNT;
			send_modes();
			show_modes();
		} else {
			return false;
		}
		show_state();
		return true;
	case SDL_MOUSEMOTION:
		x = ev->motion.x;
		y = ev->motion.y;
		if (view.seeking) {
			view.seek_to = seek_at(x);
		} else if (view.setting_volume) {
			int v = ui_slider_value_at(&view.vol, x);

			if (v == volume)
				return false;
			view.vol.value = volume = v;
			mpv_send(&player, "[\"set_property\",\"volume\",%d]", volume);
		} else if (view.touching) {
			if (!view.dragged && abs(y - view.touch_y) < view.row_h / 3)
				return false;
			view.dragged = true;
			view.scroll -= y - view.touch_y;
			view.touch_y = y;
			if (view.scroll > max_scroll())
				view.scroll = max_scroll();
			if (view.scroll < 0)
				view.scroll = 0;
			return true;
		} else {
			return false;
		}
		show_state();
		return true;
	case SDL_MOUSEBUTTONUP:
		if (view.seeking) {
			mpv_send(&player, "[\"seek\",%.1f,\"absolute\"]", view.seek_to);
			view.st.pos = view.seek_to;
		} else if (view.touching && !view.dragged) {
			tap_row(ev->button.y);
		} else if (!view.setting_volume) {
			view.touching = false;
			return false;
		}
		view.seeking = view.setting_volume = view.touching = false;
		show_state();
		return true;
	}
	return false;
}

static bool music_back(void)
{
	char *slash = strrchr(cwd, '/');

	if (strcmp(cwd, root) == 0 || !slash)
		return false;
	*slash = '\0';
	if (view.entries)
		load_folder();
	return true;
}

static void draw_rows(SDL_Renderer *r)
{
	int first = view.scroll / view.row_h;
	int pad = view.row_h / 3;
	char path[MPV_PATH_MAX];

	SDL_RenderSetClipRect(r, &view.list);
	for (int i = first; i < view.count && i < first + SLOTS; i++) {
		const struct entry *e = &view.entries[i];
		struct ui_label *label = &view.rows[i % SLOTS];
		SDL_Rect row = { view.list.x, view.list.y + i * view.row_h - view.scroll, view.list.w, view.row_h - 2 };
		bool playing = !e->dir && !view.st.idle && entry_path(e, path, sizeof(path)) &&
			       strcmp(path, view.st.path) == 0;

		if (row.y >= view.list.y + view.list.h)
			break;
		if (playing)
			SDL_SetRenderDrawColor(r, 0x2c, 0x4a, 0x7c, 0xff);
		else
			SDL_SetRenderDrawColor(r, 0x2a, 0x2e, 0x38, 0xff);
		SDL_RenderFillRect(r, &row);
		ui_label_set_fit(label, r, view.ctx.font, ui_text, row.w - 3 * pad - view.enter.w, e->name);
		ui_label_draw(label, r, row.x + pad, row.y + (row.h - label->h) / 2);
		if (e->dir)
			ui_label_draw(&view.enter, r, row.x + row.w - pad - view.enter.w,
				      row.y + (row.h - view.enter.h) / 2);
	}
	SDL_RenderSetClipRect(r, NULL);

	if (max_scroll()) {
		int total = view.count * view.row_h;
		SDL_Rect thumb = { view.list.x + view.list.w - 4, view.list.y + view.list.h * view.scroll / total, 4,
				   view.list.h * view.list.h / total };

		SDL_SetRenderDrawColor(r, ui_muted.r, ui_muted.g, ui_muted.b, 0xff);
		SDL_RenderFillRect(r, &thumb);
	}
}

static void music_draw(void)
{
	SDL_Renderer *r = view.ctx.r;
	int text_y = view.bar.y - view.area.h / 80 - view.line_h;
	double at = view.seeking ? view.seek_to : view.st.pos;
	SDL_Rect fill = view.bar;

	ui_label_draw(&view.folder, r, view.area.x, view.area.y + (view.row_h - view.folder.h) / 2);
	ui_button_draw(&view.shuffle, r);
	ui_button_draw(&view.repeat, r);
	if (view.count)
		draw_rows(r);
	else
		ui_label_draw(&view.empty, r, view.list.x, view.list.y + view.row_h / 3);

	ui_label_draw(&view.title, r, view.area.x, text_y);
	ui_label_draw(&view.time, r, view.area.x + view.area.w - view.time.w, text_y);
	SDL_SetRenderDrawColor(r, 0x2a, 0x2e, 0x38, 0xff);
	SDL_RenderFillRect(r, &view.bar);
	if (!view.st.idle && view.st.duration > 0) {
		fill.w = (int)(view.bar.w * (at < view.st.duration ? at / view.st.duration : 1.0));
		SDL_SetRenderDrawColor(r, 0x4c, 0x8d, 0xf6, 0xff);
		SDL_RenderFillRect(r, &fill);
	}
	ui_button_draw(&view.prev, r);
	ui_button_draw(&view.play, r);
	ui_button_draw(&view.next, r);
	ui_button_draw(&view.stop, r);
	ui_slider_draw(&view.vol, r);
}

static void music_close(void)
{
	/* mpv goes on playing; with nothing loaded it quits. */
	mpv_watch(&player, false);
	free(view.entries);
	view.entries = NULL;
	view.count = 0;
	for (int i = 0; i < SLOTS; i++)
		ui_label_free(&view.rows[i]);
	ui_label_free(&view.folder);
	ui_label_free(&view.enter);
	ui_label_free(&view.empty);
	ui_label_free(&view.title);
	ui_label_free(&view.time);
	ui_label_free(&view.prev.label);
	ui_label_free(&view.play.label);
	ui_label_free(&view.next.label);
	ui_label_free(&view.stop.label);
	ui_label_free(&view.shuffle.label);
	ui_label_free(&view.repeat.label);
	ui_label_free(&view.vol.caption);
}

static void music_shutdown(void)
{
	mpv_quit(&player);
}

const struct app_def music_app = {
	.name = "Music",
	.open = music_open,
	.event = music_event,
	.draw = music_draw,
	.close = music_close,
	.back = music_back,
	.shutdown = music_shutdown,
};
