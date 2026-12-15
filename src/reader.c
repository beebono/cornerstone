/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SDL_image.h>

#include "apps.h"
#include "media.h"
#include "sysfs.h"
#include "ui.h"

/* Rendered PDF pages land here and are deleted once loaded. */
#define PAGE_DIR "/tmp/cornerstone-reader"
/* Longest side kept for an image; bigger ones are scaled down when loaded. */
#define IMAGE_MAX 2048

enum { ZOOM_FIT, ZOOM_WIDTH, ZOOM_BIG, ZOOM_COUNT };
static const char *const zoom_names[ZOOM_COUNT] = { "Fit", "Width", "Zoom" };

extern char **environ;

/* Numbers each PDF render so a result that arrives late can be told apart. */
static int generation;
static Uint32 page_ready_event;

static struct {
	struct app_ctx ctx;
	SDL_Rect area, bar, page;

	struct media_entry entries[MEDIA_MAX];
	struct ui_button rows[MEDIA_MAX];
	int count;
	struct ui_label empty[3];
	/* Index of the entry being viewed, or -1 for the list. */
	int open;

	SDL_Texture *tex;
	int tex_w, tex_h;
	int zoom;
	int pan_x, pan_y;
	bool touching;
	int touch_x, touch_y;

	int page_no, pages;
	bool rendering;
	pid_t child;
	struct ui_button prev, next, zoom_btn;
	struct ui_label status;
} view;

static void page_path(int gen, char *out, size_t n, bool with_ext)
{
	snprintf(out, n, PAGE_DIR "/%d%s", gen, with_ext ? ".png" : "");
}

static void clear_page_dir(void)
{
	char path[300];
	struct dirent *e;
	DIR *d;

	mkdir(PAGE_DIR, 0700);
	d = opendir(PAGE_DIR);
	if (!d)
		return;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), PAGE_DIR "/%s", e->d_name);
		unlink(path);
	}
	closedir(d);
}

/* Runs argv with its stdout on a pipe and returns the read end, or -1. */
static int spawn_piped(char *const argv[], pid_t *pid)
{
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attr;
	sigset_t defaults;
	int fds[2];
	int err;

	if (pipe2(fds, O_CLOEXEC) != 0)
		return -1;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
	posix_spawnattr_init(&attr);
	sigemptyset(&defaults);
	sigaddset(&defaults, SIGCHLD);
	posix_spawnattr_setsigdefault(&attr, &defaults);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);
	err = posix_spawnp(pid, argv[0], &actions, &attr, argv, environ);
	posix_spawnattr_destroy(&attr);
	posix_spawn_file_actions_destroy(&actions);
	close(fds[1]);
	if (err) {
		fprintf(stderr, "reader: %s: %s\n", argv[0], strerror(err));
		close(fds[0]);
		return -1;
	}
	return fds[0];
}

static int pdf_pages(const char *path)
{
	char *argv[] = { "pdfinfo", (char *)path, NULL };
	char buf[4096];
	size_t len = 0;
	ssize_t got;
	pid_t pid;
	char *line;
	int fd = spawn_piped(argv, &pid);

	if (fd < 0)
		return 0;
	while (len < sizeof(buf) - 1 && (got = read(fd, buf + len, sizeof(buf) - 1 - len)) > 0)
		len += (size_t)got;
	close(fd);
	buf[len] = '\0';
	line = strstr(buf, "Pages:");
	return line ? atoi(line + 6) : 0;
}

struct waiter {
	int fd;
	int generation;
};

/* The pipe closes when pdftoppm exits; tell the main loop which render that was. */
static int wait_for_page(void *data)
{
	struct waiter *w = data;
	SDL_Event ev = { 0 };
	char buf[256];

	while (read(w->fd, buf, sizeof(buf)) > 0)
		;
	close(w->fd);
	ev.type = page_ready_event;
	ev.user.code = w->generation;
	free(w);
	SDL_PushEvent(&ev);
	return 0;
}

/* Images have no page buttons, so their name starts at the left edge. */
static int status_x(void)
{
	if (view.open >= 0 && !view.entries[view.open].pdf)
		return view.bar.x;
	return view.next.rect.x + view.next.rect.w + view.bar.h / 2;
}

static void set_status(const char *text)
{
	ui_label_set_fit(&view.status, view.ctx.r, view.ctx.font, ui_muted,
			 view.zoom_btn.rect.x - view.bar.h / 4 - status_x(), text);
}

static void show_position(void)
{
	char buf[UI_TEXT_MAX];

	if (view.entries[view.open].pdf && view.pages) {
		snprintf(buf, sizeof(buf), "%d / %d", view.page_no, view.pages);
		set_status(buf);
	} else {
		set_status(view.entries[view.open].label);
	}
}

static void drop_texture(void)
{
	if (view.tex)
		SDL_DestroyTexture(view.tex);
	view.tex = NULL;
}

static void cancel_render(void)
{
	if (view.rendering && view.child > 0)
		kill(view.child, SIGTERM);
	view.rendering = false;
	/* Whatever is still on its way now carries an old number. */
	generation++;
}

static bool load_texture(const char *path)
{
	SDL_Surface *s = IMG_Load(path);
	SDL_RendererInfo info;
	int limit = IMAGE_MAX;

	drop_texture();
	if (!s) {
		fprintf(stderr, "reader: %s: %s\n", path, IMG_GetError());
		return false;
	}
	if (SDL_GetRendererInfo(view.ctx.r, &info) == 0 && info.max_texture_width > 0 && info.max_texture_width < limit)
		limit = info.max_texture_width;
	if (s->w > limit || s->h > limit) {
		int w = s->w >= s->h ? limit : (int)((long)s->w * limit / s->h);
		int h = s->w >= s->h ? (int)((long)s->h * limit / s->w) : limit;
		SDL_Surface *same = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ARGB8888, 0);
		SDL_Surface *small = SDL_CreateRGBSurfaceWithFormat(0, w > 0 ? w : 1, h > 0 ? h : 1, 32,
								    SDL_PIXELFORMAT_ARGB8888);

		SDL_FreeSurface(s);
		s = NULL;
		if (same && small) {
			SDL_SetSurfaceBlendMode(same, SDL_BLENDMODE_NONE);
			SDL_BlitScaled(same, NULL, small, NULL);
			s = small;
			small = NULL;
		}
		if (same)
			SDL_FreeSurface(same);
		if (small)
			SDL_FreeSurface(small);
		if (!s)
			return false;
	}
	view.tex = SDL_CreateTextureFromSurface(view.ctx.r, s);
	view.tex_w = s->w;
	view.tex_h = s->h;
	SDL_FreeSurface(s);
	if (view.tex)
		SDL_SetTextureScaleMode(view.tex, SDL_ScaleModeLinear);
	return view.tex != NULL;
}

/* PDF pages are rendered at the width they are shown at, so text stays sharp. */
static int render_width(void)
{
	return view.zoom == ZOOM_BIG ? view.page.w * 3 / 2 : view.page.w;
}

static void render_page(void)
{
	char first[16], width[16], out[64];
	struct waiter *w;
	int fd;

	cancel_render();
	page_path(generation, out, sizeof(out), false);
	snprintf(first, sizeof(first), "%d", view.page_no);
	snprintf(width, sizeof(width), "%d", render_width());
	char *argv[] = { "pdftoppm", "-png", "-singlefile", "-f", first, "-l", first, "-scale-to-x", width,
			 "-scale-to-y", "-1", view.entries[view.open].path, out, NULL };

	fd = spawn_piped(argv, &view.child);
	w = fd >= 0 ? malloc(sizeof(*w)) : NULL;
	if (!w) {
		if (fd >= 0)
			close(fd);
		set_status("Can't render this PDF");
		return;
	}
	w->fd = fd;
	w->generation = generation;
	view.rendering = true;
	set_status("Rendering...");
	SDL_DetachThread(SDL_CreateThread(wait_for_page, "reader-page", w));
}

static void page_ready(int gen)
{
	char path[64];

	page_path(gen, path, sizeof(path), true);
	if (gen == generation && view.rendering && view.open >= 0) {
		view.rendering = false;
		if (load_texture(path))
			show_position();
		else
			set_status("Can't render this page");
	}
	unlink(path);
}

static void open_entry(int i)
{
	view.open = i;
	view.zoom = view.entries[i].pdf ? ZOOM_WIDTH : ZOOM_FIT;
	view.pan_x = view.pan_y = 0;
	view.page_no = 1;
	view.pages = 0;
	ui_label_set(&view.zoom_btn.label, view.ctx.r, view.ctx.font, ui_text, "%s", zoom_names[view.zoom]);
	if (view.entries[i].pdf) {
		view.pages = pdf_pages(view.entries[i].path);
		render_page();
	} else if (load_texture(view.entries[i].path)) {
		show_position();
	} else {
		set_status("Can't open this image");
	}
}

static void close_entry(void)
{
	cancel_render();
	drop_texture();
	view.open = -1;
}

/* Where the page is drawn: centred when it fits, panned when it doesn't. */
static SDL_Rect page_dest(void)
{
	double fit_w = (double)view.page.w / view.tex_w;
	double fit_h = (double)view.page.h / view.tex_h;
	double scale = view.zoom == ZOOM_FIT ? (fit_w < fit_h ? fit_w : fit_h) : fit_w;
	int max_x, max_y;
	SDL_Rect d;

	if (view.zoom == ZOOM_BIG)
		scale *= 1.5;
	d.w = (int)(view.tex_w * scale);
	d.h = (int)(view.tex_h * scale);
	max_x = d.w > view.page.w ? d.w - view.page.w : 0;
	max_y = d.h > view.page.h ? d.h - view.page.h : 0;
	if (view.pan_x > max_x)
		view.pan_x = max_x;
	if (view.pan_y > max_y)
		view.pan_y = max_y;
	if (view.pan_x < 0)
		view.pan_x = 0;
	if (view.pan_y < 0)
		view.pan_y = 0;
	d.x = d.w > view.page.w ? view.page.x - view.pan_x : view.page.x + (view.page.w - d.w) / 2;
	d.y = d.h > view.page.h ? view.page.y - view.pan_y : view.page.y + (view.page.h - d.h) / 2;
	return d;
}

static void turn_page(int dir)
{
	int to = view.page_no + dir;

	if (!view.entries[view.open].pdf || to < 1 || (view.pages && to > view.pages))
		return;
	view.page_no = to;
	view.pan_y = 0;
	render_page();
}

static void cycle_zoom(void)
{
	int before = render_width();

	view.zoom = (view.zoom + 1) % ZOOM_COUNT;
	ui_label_set(&view.zoom_btn.label, view.ctx.r, view.ctx.font, ui_text, "%s", zoom_names[view.zoom]);
	if (view.entries[view.open].pdf && render_width() != before)
		render_page();
}

static void reader_open(const struct app_ctx *ctx, const SDL_Rect *area)
{
	char name[128], dir[SYSFS_PATH_MAX];
	int gap = area->h / 40;
	int bar_h = area->h / 8;
	int row_h = (area->h - gap * (MEDIA_MAX / 2 - 1)) / (MEDIA_MAX / 2);
	int col_w = (area->w - gap) / 2;
	int unit = area->w / 12;

	if (!page_ready_event)
		page_ready_event = SDL_RegisterEvents(1);
	clear_page_dir();

	memset(&view, 0, sizeof(view));
	view.ctx = *ctx;
	view.area = *area;
	view.open = -1;
	view.bar = (SDL_Rect){ area->x, area->y, area->w, bar_h };
	view.page = (SDL_Rect){ area->x, area->y + bar_h + gap, area->w, area->h - bar_h - gap };
	view.prev.rect = (SDL_Rect){ area->x, area->y, 2 * unit - gap, bar_h };
	view.next.rect = (SDL_Rect){ area->x + 2 * unit, area->y, 2 * unit - gap, bar_h };
	view.zoom_btn.rect = (SDL_Rect){ area->x + area->w - 3 * unit, area->y, 3 * unit, bar_h };
	ui_label_set(&view.prev.label, ctx->r, ctx->font, ui_text, "<");
	ui_label_set(&view.next.label, ctx->r, ctx->font, ui_text, ">");

	view.count = media_find(view.entries, MEDIA_MAX, name, sizeof(name));
	for (int i = 0; i < view.count; i++) {
		view.rows[i].rect = (SDL_Rect){ area->x + (i % 2) * (col_w + gap), area->y + (i / 2) * (row_h + gap),
						col_w, row_h };
		ui_label_set_fit(&view.rows[i].label, ctx->r, ctx->font, ui_text, col_w - 2 * gap,
				 view.entries[i].label);
	}
	if (!view.count) {
		media_folder(name, dir, sizeof(dir));
		ui_label_set(&view.empty[0], ctx->r, ctx->font, ui_text, "Nothing to read for %.36s", name);
		ui_label_set(&view.empty[1], ctx->r, ctx->font, ui_muted, "Scrape a manual or map, or put images and PDFs in");
		ui_label_set_fit(&view.empty[2], ctx->r, ctx->font, ui_muted, area->w, dir);
	}
}

static bool reader_event(const SDL_Event *ev)
{
	if (ev->type == page_ready_event) {
		page_ready(ev->user.code);
		return true;
	}
	if (view.open < 0) {
		if (ev->type != SDL_MOUSEBUTTONDOWN)
			return false;
		for (int i = 0; i < view.count; i++) {
			if (ui_hit(&view.rows[i].rect, ev->button.x, ev->button.y)) {
				open_entry(i);
				return true;
			}
		}
		return false;
	}

	switch (ev->type) {
	case SDL_MOUSEBUTTONDOWN:
		if (ui_hit(&view.zoom_btn.rect, ev->button.x, ev->button.y)) {
			cycle_zoom();
		} else if (view.entries[view.open].pdf && ui_hit(&view.prev.rect, ev->button.x, ev->button.y)) {
			turn_page(-1);
		} else if (view.entries[view.open].pdf && ui_hit(&view.next.rect, ev->button.x, ev->button.y)) {
			turn_page(1);
		} else if (ui_hit(&view.page, ev->button.x, ev->button.y)) {
			view.touching = true;
			view.touch_x = ev->button.x;
			view.touch_y = ev->button.y;
			return false;
		} else {
			return false;
		}
		return true;
	case SDL_MOUSEMOTION:
		if (!view.touching || !view.tex)
			return false;
		view.pan_x -= ev->motion.x - view.touch_x;
		view.pan_y -= ev->motion.y - view.touch_y;
		view.touch_x = ev->motion.x;
		view.touch_y = ev->motion.y;
		return true;
	case SDL_MOUSEBUTTONUP:
		view.touching = false;
		return false;
	}
	return false;
}

static bool reader_back(void)
{
	if (view.open < 0)
		return false;
	close_entry();
	return true;
}

static void reader_draw(void)
{
	SDL_Renderer *r = view.ctx.r;

	if (view.open < 0) {
		for (int i = 0; i < view.count; i++)
			ui_button_draw(&view.rows[i], r);
		for (int i = 0; i < 3 && !view.count; i++)
			ui_label_draw(&view.empty[i], r, view.area.x, view.area.y + i * view.area.h / 8);
		return;
	}

	SDL_SetRenderDrawColor(r, 0x1c, 0x1f, 0x27, 0xff);
	SDL_RenderFillRect(r, &view.page);
	if (view.tex) {
		SDL_Rect dst = page_dest();

		SDL_RenderSetClipRect(r, &view.page);
		SDL_RenderCopy(r, view.tex, NULL, &dst);
		SDL_RenderSetClipRect(r, NULL);
	}
	if (view.entries[view.open].pdf) {
		ui_button_draw(&view.prev, r);
		ui_button_draw(&view.next, r);
	}
	ui_button_draw(&view.zoom_btn, r);
	ui_label_draw(&view.status, r, status_x(), view.bar.y + (view.bar.h - view.status.h) / 2);
}

static void reader_close(void)
{
	close_entry();
	for (int i = 0; i < MEDIA_MAX; i++)
		ui_label_free(&view.rows[i].label);
	for (int i = 0; i < 3; i++)
		ui_label_free(&view.empty[i]);
	ui_label_free(&view.prev.label);
	ui_label_free(&view.next.label);
	ui_label_free(&view.zoom_btn.label);
	ui_label_free(&view.status);
}

const struct app_def reader_app = {
	.name = "Reader",
	.open = reader_open,
	.event = reader_event,
	.draw = reader_draw,
	.close = reader_close,
	.back = reader_back,
};
