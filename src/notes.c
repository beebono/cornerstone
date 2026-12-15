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
/* Only the end of a long note is drawn, which bounds the text texture. */
#define TAIL_BYTES 1024
/* Share of the app area the keyboard takes while typing. */
#define KEYBOARD_PERCENT 60

static struct {
	char text[NOTE_MAX];
	size_t len;
	char path[SYSFS_PATH_MAX];
	bool unsaved;
} note;

static struct {
	struct app_ctx ctx;
	SDL_Rect area;
	SDL_Rect header;
	struct ui_label caption;
	struct ui_button toggle;
	SDL_Texture *body;
	int body_w, body_h;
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

static SDL_Rect body_rect(void)
{
	int gap = view.area.h / 30;
	int top = view.header.y + view.header.h + gap;

	/* While typing the caption goes away and the text sits beside the Done button. */
	if (view.editing)
		return (SDL_Rect){ view.area.x, view.area.y, view.toggle.rect.x - gap - view.area.x,
				   view.area.h * (100 - KEYBOARD_PERCENT) / 100 - gap };
	return (SDL_Rect){ view.area.x, top, view.area.w, view.area.y + view.area.h - top };
}

static void render(void)
{
	char buf[TAIL_BYTES + 8];
	const char *start = note.text;
	int pad = view.area.h / 30;
	SDL_Surface *s;

	if (view.body)
		SDL_DestroyTexture(view.body);
	view.body = NULL;

	if (note.len > TAIL_BYTES) {
		start += note.len - TAIL_BYTES;
		while (((unsigned char)*start & 0xc0) == 0x80)
			start++;
	}
	if (view.editing)
		snprintf(buf, sizeof(buf), "%.*s_", TAIL_BYTES, start);
	else
		snprintf(buf, sizeof(buf), "%.*s", TAIL_BYTES, note.len ? start : "Tap here to write");

	s = TTF_RenderUTF8_Blended_Wrapped(view.ctx.font, buf, note.len || view.editing ? ui_text : ui_muted,
					   (Uint32)(body_rect().w - 2 * pad));
	if (!s)
		return;
	view.body = SDL_CreateTextureFromSurface(view.ctx.r, s);
	view.body_w = s->w;
	view.body_h = s->h;
	SDL_FreeSurface(s);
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
	render();
}

static void append(const char *text)
{
	size_t n = strlen(text);

	if (!n || note.len + n >= NOTE_MAX)
		return;
	memcpy(note.text + note.len, text, n + 1);
	note.len += n;
	note.unsaved = true;
}

static void erase_last(void)
{
	if (!note.len)
		return;
	do {
		note.len--;
	} while (note.len && ((unsigned char)note.text[note.len] & 0xc0) == 0x80);
	note.text[note.len] = '\0';
	note.unsaved = true;
}

static void notes_open(const struct app_ctx *ctx, const SDL_Rect *area)
{
	char rom[1024], name[128];
	int button_w = area->w / 5;

	memset(&view, 0, sizeof(view));
	view.ctx = *ctx;
	view.area = *area;
	view.header = (SDL_Rect){ area->x, area->y, area->w, area->h / 7 };
	view.toggle.rect = (SDL_Rect){ area->x + area->w - button_w, area->y, button_w, view.header.h };

	if (game_current_rom(rom, sizeof(rom)))
		game_name(rom, name, sizeof(name));
	else
		snprintf(name, sizeof(name), "General");
	load(name);

	ui_label_set(&view.caption, ctx->r, ctx->font, ui_muted, "Notes: %.48s", name);
	ui_label_set(&view.toggle.label, ctx->r, ctx->font, ui_text, "Type");
	render();
}

static bool notes_event(const SDL_Event *ev)
{
	SDL_Rect body = body_rect();
	const char *text = NULL;

	if (view.editing) {
		enum keyboard_result result = keyboard_event(&view.keyboard, ev, &text);

		if (result == KEYBOARD_TEXT)
			append(text);
		else if (result == KEYBOARD_ENTER)
			append("\n");
		else if (result == KEYBOARD_BACKSPACE)
			erase_last();
		if (result != KEYBOARD_NONE) {
			if (result != KEYBOARD_REDRAW)
				render();
			return true;
		}
	}
	if (ev->type != SDL_MOUSEBUTTONDOWN)
		return false;
	if (ui_hit(&view.toggle.rect, ev->button.x, ev->button.y)) {
		set_editing(!view.editing);
		return true;
	}
	if (!view.editing && ui_hit(&body, ev->button.x, ev->button.y)) {
		set_editing(true);
		return true;
	}
	return false;
}

static void notes_draw(void)
{
	SDL_Renderer *r = view.ctx.r;
	SDL_Rect body = body_rect();
	int pad = view.area.h / 30;

	if (!view.editing)
		ui_label_draw(&view.caption, r, view.header.x, view.header.y + (view.header.h - view.caption.h) / 2);
	ui_button_draw(&view.toggle, r);

	if (view.editing)
		keyboard_draw(&view.keyboard);
	SDL_SetRenderDrawColor(r, 0x1c, 0x1f, 0x27, 0xff);
	SDL_RenderFillRect(r, &body);
	if (!view.body)
		return;

	/* Text that is taller than the box shows its end, where typing happens. */
	SDL_Rect inner = { body.x + pad, body.y + pad, body.w - 2 * pad, body.h - 2 * pad };
	SDL_Rect dst = { inner.x, inner.y, view.body_w, view.body_h };

	if (view.body_h > inner.h)
		dst.y = inner.y + inner.h - view.body_h;
	SDL_RenderSetClipRect(r, &inner);
	SDL_RenderCopy(r, view.body, NULL, &dst);
	SDL_RenderSetClipRect(r, NULL);
}

static void notes_close(void)
{
	set_editing(false);
	save();
	ui_label_free(&view.caption);
	ui_label_free(&view.toggle.label);
	if (view.body)
		SDL_DestroyTexture(view.body);
	view.body = NULL;
}

const struct app_def notes_app = {
	.name = "Notes",
	.open = notes_open,
	.event = notes_event,
	.draw = notes_draw,
	.close = notes_close,
};
