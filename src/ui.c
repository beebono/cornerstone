/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

bool ui_label_set(struct ui_label *l, SDL_Renderer *r, TTF_Font *font, SDL_Color color, const char *fmt, ...)
{
	char text[UI_TEXT_MAX];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);

	if (l->tex && strcmp(text, l->text) == 0)
		return false;

	ui_label_free(l);
	strcpy(l->text, text);
	if (!*text)
		return true;

	SDL_Surface *s = TTF_RenderUTF8_Blended(font, text, color);
	if (!s)
		return true;
	l->tex = SDL_CreateTextureFromSurface(r, s);
	l->w = s->w;
	l->h = s->h;
	SDL_FreeSurface(s);
	return true;
}

void ui_label_set_fit(struct ui_label *l, SDL_Renderer *r, TTF_Font *font, SDL_Color color, int max_w,
		      const char *text)
{
	char buf[UI_TEXT_MAX];
	int dots_w = 0, count = 0, extent = 0;
	size_t len;

	snprintf(buf, sizeof(buf), "%s", text);
	if (TTF_SizeUTF8(font, buf, &extent, NULL) == 0 && extent > max_w) {
		TTF_SizeUTF8(font, "...", &dots_w, NULL);
		TTF_MeasureUTF8(font, buf, max_w > dots_w ? max_w - dots_w : 0, &extent, &count);
		/* count is in characters; walk that many forward, keeping room for the dots. */
		for (len = 0; buf[len] && count > 0 && len < sizeof(buf) - 4; count--) {
			len++;
			while ((buf[len] & 0xc0) == 0x80)
				len++;
		}
		while (len > 0 && buf[len - 1] == ' ')
			len--;
		strcpy(buf + len, "...");
	}
	ui_label_set(l, r, font, color, "%s", buf);
}

void ui_label_draw(const struct ui_label *l, SDL_Renderer *r, int x, int y)
{
	if (!l->tex)
		return;
	SDL_Rect dst = { x, y, l->w, l->h };
	SDL_RenderCopy(r, l->tex, NULL, &dst);
}

void ui_label_draw_centered(const struct ui_label *l, SDL_Renderer *r, const SDL_Rect *in)
{
	ui_label_draw(l, r, in->x + (in->w - l->w) / 2, in->y + (in->h - l->h) / 2);
}

void ui_label_free(struct ui_label *l)
{
	if (l->tex)
		SDL_DestroyTexture(l->tex);
	l->tex = NULL;
	l->w = l->h = 0;
}

bool ui_hit(const SDL_Rect *rect, int x, int y)
{
	SDL_Point p = { x, y };

	return SDL_PointInRect(&p, rect);
}

void ui_button_draw(const struct ui_button *b, SDL_Renderer *r)
{
	if (b->pressed)
		SDL_SetRenderDrawColor(r, 0x50, 0x58, 0x68, 0xff);
	else
		SDL_SetRenderDrawColor(r, 0x2a, 0x2e, 0x38, 0xff);
	SDL_RenderFillRect(r, &b->rect);
	ui_label_draw_centered(&b->label, r, &b->rect);
}

const SDL_Color ui_text = { 0xe6, 0xe8, 0xec, 0xff };
const SDL_Color ui_muted = { 0x9a, 0xa0, 0xac, 0xff };

int ui_slider_value_at(const struct ui_slider *s, int x)
{
	int v = (x - s->rect.x) * 100 / (s->rect.w > 0 ? s->rect.w : 1);

	if (v < s->min)
		v = s->min;
	return v > 100 ? 100 : v;
}

void ui_slider_draw(const struct ui_slider *s, SDL_Renderer *r)
{
	int th = s->rect.h * 2 / 5;
	SDL_Rect track = { s->rect.x, s->rect.y + s->rect.h - th, s->rect.w, th };
	SDL_Rect fill = track;

	fill.w = track.w * s->value / 100;
	ui_label_draw(&s->caption, r, s->rect.x, s->rect.y);
	SDL_SetRenderDrawColor(r, 0x2a, 0x2e, 0x38, 0xff);
	SDL_RenderFillRect(r, &track);
	SDL_SetRenderDrawColor(r, 0x4c, 0x8d, 0xf6, 0xff);
	SDL_RenderFillRect(r, &fill);
}

int ui_option_hit(const struct ui_option *o, int x, int y)
{
	if (!ui_hit(&o->box, x, y))
		return 0;
	return x < o->box.x + o->box.w / 2 ? -1 : 1;
}

static void chevron(SDL_Renderer *r, int cx, int cy, int size, int dir)
{
	for (int t = 0; t < 2; t++) {
		SDL_RenderDrawLine(r, cx - dir * size / 2 + t, cy - size, cx + dir * size / 2 + t, cy);
		SDL_RenderDrawLine(r, cx + dir * size / 2 + t, cy, cx - dir * size / 2 + t, cy + size);
	}
}

void ui_option_draw(const struct ui_option *o, SDL_Renderer *r)
{
	int size = o->box.h / 5;

	ui_label_draw(&o->caption, r, o->rect.x, o->rect.y + (o->rect.h - o->caption.h) / 2);
	SDL_SetRenderDrawColor(r, 0x2a, 0x2e, 0x38, 0xff);
	SDL_RenderFillRect(r, &o->box);
	ui_label_draw_centered(&o->value, r, &o->box);
	SDL_SetRenderDrawColor(r, ui_muted.r, ui_muted.g, ui_muted.b, 0xff);
	chevron(r, o->box.x + size * 3 / 2, o->box.y + o->box.h / 2, size, -1);
	chevron(r, o->box.x + o->box.w - size * 3 / 2, o->box.y + o->box.h / 2, size, 1);
}

void ui_check_draw(const struct ui_check *c, SDL_Renderer *r)
{
	int side = c->rect.h * 3 / 4;
	SDL_Rect box = { c->rect.x, c->rect.y + (c->rect.h - side) / 2, side, side };
	SDL_Rect mark = { box.x + side / 4, box.y + side / 4, side - side / 2, side - side / 2 };

	SDL_SetRenderDrawColor(r, 0x2a, 0x2e, 0x38, 0xff);
	SDL_RenderFillRect(r, &box);
	if (c->checked) {
		SDL_SetRenderDrawColor(r, 0x4c, 0x8d, 0xf6, 0xff);
		SDL_RenderFillRect(r, &mark);
	}
	ui_label_draw(&c->caption, r, box.x + side + side / 2, c->rect.y + (c->rect.h - c->caption.h) / 2);
}
