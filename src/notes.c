/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "apps.h"
#include "game.h"
#include "keyboard.h"
#include "sysfs.h"
#include "ui.h"

#define NOTES_DIR "/storage/.config/cornerstone/notes"
#define NOTE_MAX 4096
/* Share of the app area the keyboard takes while typing. */
#define KEYBOARD_PERCENT 60
/* Only the lines on screen are held as textures. */
#define VISIBLE_MAX 24
#define LINE_BYTES 1024

static struct {
	char text[NOTE_MAX];
	size_t len;
	size_t cursor;
	char path[SYSFS_PATH_MAX];
	bool unsaved;
} note;

/* The note wrapped to the text box: byte ranges into note.text, newlines excluded. */
static struct {
	unsigned short start, len;
} lines[NOTE_MAX + 1];
static int line_count;

static struct {
	struct app_ctx ctx;
	SDL_Rect area;
	SDL_Rect header;
	struct ui_label caption;
	struct ui_label hint;
	struct ui_button toggle;
	struct ui_button left, right;
	SDL_Texture *rows[VISIBLE_MAX];
	int row_w[VISIBLE_MAX], row_h[VISIBLE_MAX];
	int row_count;
	int line_h;
	int visible;
	int scroll;
	/* A touch in the text box: a drag scrolls, a tap places the cursor. */
	bool touching, dragged;
	int touch_x, touch_y, drag_y;
	int cursor_x;
	bool editing;
	struct keyboard keyboard;
} view;

static void make_dirs(char *path)
{
	for (char *p = path + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		mkdir(path, 0755);
		*p = '/';
	}
	mkdir(path, 0755);
}

static void load(const char *name)
{
	char dir[SYSFS_PATH_MAX];
	FILE *f;

	note.len = 0;
	note.unsaved = false;
	note.path[0] = '\0';
	if (!sysfs_resolve(dir, sizeof(dir), NOTES_DIR))
		return;
	make_dirs(dir);
	if (!sysfs_resolve(note.path, sizeof(note.path), NOTES_DIR "/%s.txt", name)) {
		note.path[0] = '\0';
		return;
	}
	f = fopen(note.path, "re");
	if (f) {
		note.len = fread(note.text, 1, NOTE_MAX - 1, f);
		fclose(f);
	}
	note.text[note.len] = '\0';
	note.cursor = note.len;
}

static void save(void)
{
	char tmp[SYSFS_PATH_MAX + 8];
	FILE *f;

	if (!note.unsaved || !*note.path)
		return;
	snprintf(tmp, sizeof(tmp), "%s.tmp", note.path);
	f = fopen(tmp, "we");
	if (!f) {
		fprintf(stderr, "notes: %s: %s\n", tmp, strerror(errno));
		return;
	}
	bool ok = fwrite(note.text, 1, note.len, f) == note.len;
	if (fclose(f) == 0 && ok && rename(tmp, note.path) == 0)
		note.unsaved = false;
}

static int pad(void)
{
	return view.area.h / 30;
}

static SDL_Rect body_rect(void)
{
	int gap = pad();
	int top = view.header.y + view.header.h + gap;

	/* While typing the caption goes away and the text sits beside the buttons. */
	if (view.editing)
		return (SDL_Rect){ view.area.x, view.area.y, view.toggle.rect.x - gap - view.area.x,
				   view.area.h * (100 - KEYBOARD_PERCENT) / 100 - gap };
	return (SDL_Rect){ view.area.x, top, view.area.w, view.area.y + view.area.h - top };
}

static SDL_Rect text_rect(void)
{
	SDL_Rect body = body_rect();

	/* The right edge is kept free for the scroll arrows. */
	return (SDL_Rect){ body.x + pad(), body.y + pad(), body.w - 3 * pad() - view.line_h / 2, body.h - 2 * pad() };
}

static size_t utf8_bytes(const char *s, int chars)
{
	size_t i = 0;

	while (chars-- > 0 && s[i]) {
		i++;
		while (((unsigned char)s[i] & 0xc0) == 0x80)
			i++;
	}
	return i;
}

static void add_line(size_t start, size_t len)
{
	if (line_count > NOTE_MAX)
		return;
	lines[line_count].start = (unsigned short)start;
	lines[line_count].len = (unsigned short)len;
	line_count++;
}

static void wrap(int width)
{
	static char para[NOTE_MAX];
	size_t pos = 0;

	line_count = 0;
	for (;;) {
		size_t end = pos;

		while (end < note.len && note.text[end] != '\n')
			end++;
		if (pos == end)
			add_line(pos, 0);
		while (pos < end) {
			size_t n = end - pos, fit;
			int extent, count;

			memcpy(para, note.text + pos, n);
			para[n] = '\0';
			if (TTF_MeasureUTF8(view.ctx.font, para, width, &extent, &count) != 0)
				count = 0;
			fit = utf8_bytes(para, count > 0 ? count : 1);
			/* Break after the last space that fits, if there is one. */
			if (fit < n) {
				size_t space = fit;

				while (space > 0 && para[space - 1] != ' ')
					space--;
				if (space > 0)
					fit = space;
			}
			add_line(pos, fit);
			pos += fit;
		}
		if (end >= note.len)
			break;
		pos = end + 1;
	}
}

static void copy_line(int i, char *buf, size_t n)
{
	size_t len = lines[i].len < n ? lines[i].len : n - 1;

	memcpy(buf, note.text + lines[i].start, len);
	buf[len] = '\0';
}

/* A cursor at a wrap point belongs to the start of the next line. */
static int cursor_line(void)
{
	int i = line_count - 1;

	while (i > 0 && lines[i].start > note.cursor)
		i--;
	return i;
}

static void free_rows(void)
{
	for (int i = 0; i < VISIBLE_MAX; i++) {
		if (view.rows[i])
			SDL_DestroyTexture(view.rows[i]);
		view.rows[i] = NULL;
	}
	view.row_count = 0;
}

/* follow_cursor scrolls the cursor into view; a drag must not, or it would snap back. */
static void render(bool follow_cursor)
{
	SDL_Rect box = text_rect();
	char buf[LINE_BYTES];
	int visible = box.h / view.line_h;
	int at = 0;

	if (visible < 1)
		visible = 1;
	if (visible > VISIBLE_MAX)
		visible = VISIBLE_MAX;
	view.visible = visible;
	wrap(box.w);

	if (view.editing)
		at = cursor_line();
	if (view.editing && follow_cursor) {
		if (at < view.scroll)
			view.scroll = at;
		if (at >= view.scroll + visible)
			view.scroll = at - visible + 1;
	}
	if (view.scroll > line_count - visible)
		view.scroll = line_count - visible;
	if (view.scroll < 0)
		view.scroll = 0;

	free_rows();
	for (int i = 0; i < visible && view.scroll + i < line_count; i++) {
		SDL_Surface *s;

		view.row_count = i + 1;
		copy_line(view.scroll + i, buf, sizeof(buf));
		if (!*buf || !(s = TTF_RenderUTF8_Blended(view.ctx.font, buf, ui_text)))
			continue;
		view.rows[i] = SDL_CreateTextureFromSurface(view.ctx.r, s);
		view.row_w[i] = s->w;
		view.row_h[i] = s->h;
		SDL_FreeSurface(s);
	}

	view.cursor_x = 0;
	if (view.editing) {
		copy_line(at, buf, sizeof(buf));
		buf[note.cursor - lines[at].start < sizeof(buf) ? note.cursor - lines[at].start : sizeof(buf) - 1] = '\0';
		TTF_SizeUTF8(view.ctx.font, buf, &view.cursor_x, NULL);
	}
}

static void place_cursor(int x, int y)
{
	SDL_Rect box = text_rect();
	char buf[LINE_BYTES];
	int i = view.scroll + (y - box.y) / view.line_h;
	int extent, count;
	size_t offset;

	if (i < 0)
		i = 0;
	if (i >= line_count)
		i = line_count - 1;
	copy_line(i, buf, sizeof(buf));
	if (TTF_MeasureUTF8(view.ctx.font, buf, x - box.x, &extent, &count) != 0)
		count = extent = 0;
	offset = utf8_bytes(buf, count);
	/* A tap on the right half of a letter lands after it. */
	if (buf[offset]) {
		size_t next = utf8_bytes(buf, count + 1);
		char keep = buf[next];
		int width;

		buf[next] = '\0';
		if (TTF_SizeUTF8(view.ctx.font, buf, &width, NULL) == 0 && x - box.x - extent > (width - extent) / 2)
			offset = next;
		buf[next] = keep;
	}
	/* Past the space a line was wrapped at is the next line. */
	if (offset == lines[i].len && offset > 0 && buf[offset - 1] == ' ' && i + 1 < line_count &&
	    lines[i + 1].start == lines[i].start + lines[i].len)
		offset--;
	note.cursor = lines[i].start + offset;
}

static void move_cursor(int dir)
{
	if (dir < 0 && note.cursor > 0) {
		do {
			note.cursor--;
		} while (note.cursor && ((unsigned char)note.text[note.cursor] & 0xc0) == 0x80);
	} else if (dir > 0 && note.cursor < note.len) {
		do {
			note.cursor++;
		} while (note.cursor < note.len && ((unsigned char)note.text[note.cursor] & 0xc0) == 0x80);
	}
}

static void set_editing(bool on)
{
	if (view.editing == on)
		return;
	view.editing = on;
	if (on) {
		int h = view.area.h * KEYBOARD_PERCENT / 100;
		SDL_Rect keys = { view.area.x, view.area.y + view.area.h - h, view.area.w, h };

		keyboard_open(&view.keyboard, view.ctx.r, view.ctx.font, &keys);
	} else {
		keyboard_close(&view.keyboard);
		save();
	}
	ui_label_set(&view.toggle.label, view.ctx.r, view.ctx.font, ui_text, on ? "Done" : "Type");
	render(true);
}

static void insert(const char *text)
{
	size_t n = strlen(text);

	if (!n || note.len + n >= NOTE_MAX)
		return;
	memmove(note.text + note.cursor + n, note.text + note.cursor, note.len - note.cursor + 1);
	memcpy(note.text + note.cursor, text, n);
	note.len += n;
	note.cursor += n;
	note.unsaved = true;
}

static void erase_before_cursor(void)
{
	size_t end = note.cursor;

	if (!end)
		return;
	move_cursor(-1);
	memmove(note.text + note.cursor, note.text + end, note.len - end + 1);
	note.len -= end - note.cursor;
	note.unsaved = true;
}

static void notes_open(const struct app_ctx *ctx, const SDL_Rect *area)
{
	char rom[1024], name[128];
	int button_w = area->w / 5;
	int gap = area->h / 30;

	memset(&view, 0, sizeof(view));
	view.ctx = *ctx;
	view.area = *area;
	view.line_h = TTF_FontLineSkip(ctx->font);
	view.header = (SDL_Rect){ area->x, area->y, area->w, area->h / 7 };
	view.toggle.rect = (SDL_Rect){ area->x + area->w - button_w, area->y, button_w, view.header.h };
	view.left.rect = (SDL_Rect){ view.toggle.rect.x, area->y + view.header.h + gap, (button_w - gap) / 2,
				     view.header.h };
	view.right.rect = view.left.rect;
	view.right.rect.x = view.toggle.rect.x + button_w - view.right.rect.w;

	if (game_current_rom(rom, sizeof(rom)))
		game_name(rom, name, sizeof(name));
	else
		snprintf(name, sizeof(name), "General");
	load(name);

	ui_label_set(&view.caption, ctx->r, ctx->font, ui_muted, "Notes: %.48s", name);
	ui_label_set(&view.hint, ctx->r, ctx->font, ui_muted, "Empty. Tap Type to write.");
	ui_label_set(&view.toggle.label, ctx->r, ctx->font, ui_text, "Type");
	ui_label_set(&view.left.label, ctx->r, ctx->font, ui_text, "<");
	ui_label_set(&view.right.label, ctx->r, ctx->font, ui_text, ">");
	render(true);
}

static bool touch_event(const SDL_Event *ev)
{
	SDL_Rect body = body_rect();
	int lines_moved;

	switch (ev->type) {
	case SDL_MOUSEBUTTONDOWN:
		if (!ui_hit(&body, ev->button.x, ev->button.y))
			return false;
		view.touching = true;
		view.dragged = false;
		view.touch_x = ev->button.x;
		view.touch_y = view.drag_y = ev->button.y;
		return false;
	case SDL_MOUSEMOTION:
		if (!view.touching)
			return false;
		lines_moved = (ev->motion.y - view.drag_y) / view.line_h;
		if (!lines_moved)
			return false;
		view.dragged = true;
		view.drag_y += lines_moved * view.line_h;
		view.scroll -= lines_moved;
		render(false);
		return true;
	case SDL_MOUSEBUTTONUP:
		if (!view.touching)
			return false;
		view.touching = false;
		if (view.dragged || !view.editing)
			return false;
		place_cursor(view.touch_x, view.touch_y);
		render(true);
		return true;
	}
	return false;
}

static bool notes_event(const SDL_Event *ev)
{
	const char *text = NULL;

	if (view.editing) {
		enum keyboard_result result = keyboard_event(&view.keyboard, ev, &text);

		if (result == KEYBOARD_TEXT)
			insert(text);
		else if (result == KEYBOARD_ENTER)
			insert("\n");
		else if (result == KEYBOARD_BACKSPACE)
			erase_before_cursor();
		if (result != KEYBOARD_NONE) {
			if (result != KEYBOARD_REDRAW)
				render(true);
			return true;
		}
	}
	if (ev->type == SDL_MOUSEBUTTONDOWN) {
		if (ui_hit(&view.toggle.rect, ev->button.x, ev->button.y)) {
			set_editing(!view.editing);
			return true;
		}
		if (view.editing && ui_hit(&view.left.rect, ev->button.x, ev->button.y)) {
			move_cursor(-1);
			render(true);
			return true;
		}
		if (view.editing && ui_hit(&view.right.rect, ev->button.x, ev->button.y)) {
			move_cursor(1);
			render(true);
			return true;
		}
	}
	return touch_event(ev);
}

/* Points up (dir -1) or down (dir 1), with its flat side at y. */
static void scroll_arrow(SDL_Renderer *r, int right, int y, int dir)
{
	int size = view.line_h / 2;
	SDL_Color c = ui_muted;
	SDL_Vertex v[3] = {
		{ { (float)(right - size), (float)y }, c, { 0, 0 } },
		{ { (float)right, (float)y }, c, { 0, 0 } },
		{ { (float)right - size / 2.0f, (float)(y + dir * size * 3 / 4) }, c, { 0, 0 } },
	};

	SDL_RenderGeometry(r, NULL, v, 3, NULL, 0);
}

static void notes_draw(void)
{
	SDL_Renderer *r = view.ctx.r;
	SDL_Rect body = body_rect();
	SDL_Rect box = text_rect();

	ui_button_draw(&view.toggle, r);
	if (view.editing) {
		ui_button_draw(&view.left, r);
		ui_button_draw(&view.right, r);
		keyboard_draw(&view.keyboard);
	} else {
		ui_label_draw(&view.caption, r, view.header.x, view.header.y + (view.header.h - view.caption.h) / 2);
	}

	SDL_SetRenderDrawColor(r, 0x1c, 0x1f, 0x27, 0xff);
	SDL_RenderFillRect(r, &body);
	if (!note.len && !view.editing) {
		ui_label_draw(&view.hint, r, box.x, box.y);
		return;
	}

	SDL_RenderSetClipRect(r, &box);
	for (int i = 0; i < view.row_count; i++) {
		SDL_Rect dst = { box.x, box.y + i * view.line_h, view.row_w[i], view.row_h[i] };

		if (view.rows[i])
			SDL_RenderCopy(r, view.rows[i], NULL, &dst);
	}
	SDL_RenderSetClipRect(r, NULL);
	if (view.scroll > 0)
		scroll_arrow(r, body.x + body.w - pad(), body.y + pad() + view.line_h * 3 / 8, -1);
	if (view.scroll + view.visible < line_count)
		scroll_arrow(r, body.x + body.w - pad(), body.y + body.h - pad() - view.line_h * 3 / 8, 1);
	if (view.editing && cursor_line() >= view.scroll && cursor_line() < view.scroll + view.visible) {
		SDL_Rect cursor = { box.x + view.cursor_x, box.y + (cursor_line() - view.scroll) * view.line_h,
				    view.line_h / 12 + 1, view.line_h };

		SDL_SetRenderDrawColor(r, 0x4c, 0x8d, 0xf6, 0xff);
		SDL_RenderFillRect(r, &cursor);
	}
}

static void notes_close(void)
{
	set_editing(false);
	save();
	ui_label_free(&view.caption);
	ui_label_free(&view.hint);
	ui_label_free(&view.toggle.label);
	ui_label_free(&view.left.label);
	ui_label_free(&view.right.label);
	free_rows();
}

const struct app_def notes_app = {
	.name = "Notes",
	.open = notes_open,
	.event = notes_event,
	.draw = notes_draw,
	.close = notes_close,
};
