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

	/* Text is rendered white and tinted when drawn, so a theme change needs no
	 * re-render; the label only remembers which of the two text colours it has. */
	bool muted = memcmp(&color, &ui_muted, sizeof(color)) == 0;

	if (l->tex && l->muted == muted && strcmp(text, l->text) == 0)
		return false;

	ui_label_free(l);
	strcpy(l->text, text);
	if (!*text)
		return true;

	l->muted = muted;
	SDL_Surface *s = TTF_RenderUTF8_Blended(font, text, (SDL_Color){ 0xff, 0xff, 0xff, 0xff });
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
	SDL_Color c = l->muted ? ui_muted : ui_text;

	SDL_SetTextureColorMod(l->tex, c.r, c.g, c.b);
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

#define RGB(hex) { ((hex) >> 16) & 0xff, ((hex) >> 8) & 0xff, (hex) & 0xff, 0xff }

/* The themes differ only in colour; corners and handles are the same in all. */
#define ROUNDING 3

static const struct ui_theme themes[] = {
	{ "Graphite", RGB(0x18181a), RGB(0x2b2b2e), RGB(0x4a4a4f), RGB(0x202022), RGB(0xb5413c), RGB(0x5a2a28),
	  RGB(0xececec), RGB(0xa0a0a4), ROUNDING, true },
	{ "OLED", RGB(0x000000), RGB(0x1c1c1e), RGB(0x3a3a3d), RGB(0x0c0c0d), RGB(0xc2453f), RGB(0x5e2623),
	  RGB(0xe8e8e8), RGB(0x8e8e93), ROUNDING, true },
	{ "Light", RGB(0xe9e9eb), RGB(0xd2d2d6), RGB(0xb4b4ba), RGB(0xf6f6f7), RGB(0xa93a36), RGB(0xe3b9b6),
	  RGB(0x1d1d1f), RGB(0x5f5f66), ROUNDING, true },
};

struct ui_theme ui_theme;
SDL_Color ui_text;
SDL_Color ui_muted;
static int theme_unit;

void ui_theme_select(const char *name, int unit)
{
	ui_theme = themes[0];
	for (size_t i = 0; name && i < SDL_arraysize(themes); i++)
		if (SDL_strcasecmp(name, themes[i].name) == 0)
			ui_theme = themes[i];
	ui_text = ui_theme.text;
	ui_muted = ui_theme.muted;
	if (unit > 0)
		theme_unit = unit;
}

const char *const *ui_theme_names(void)
{
	static const char *names[SDL_arraysize(themes) + 1];

	for (size_t i = 0; i < SDL_arraysize(themes); i++)
		names[i] = themes[i].name;
	return names;
}

/* One quarter circle per radius in use, white so it can be tinted. Few radii
 * are ever needed; the oldest is replaced when the table is full. */
#define CORNERS 8
static struct {
	int radius;
	SDL_Texture *tex;
} corners[CORNERS];
static int next_corner;

static SDL_Texture *corner_texture(SDL_Renderer *r, int radius)
{
	SDL_Surface *s;
	SDL_Texture *tex;

	for (int i = 0; i < CORNERS; i++)
		if (corners[i].tex && corners[i].radius == radius)
			return corners[i].tex;
	s = SDL_CreateRGBSurfaceWithFormat(0, radius, radius, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s)
		return NULL;
	/* Top-left corner: the circle's centre is at the bottom right. Each pixel's
	 * alpha is the share of 4x4 sample points inside the circle. */
	for (int y = 0; y < radius; y++) {
		Uint32 *row = (Uint32 *)((Uint8 *)s->pixels + y * s->pitch);

		for (int x = 0; x < radius; x++) {
			int inside = 0;

			for (int sy = 0; sy < 4; sy++) {
				for (int sx = 0; sx < 4; sx++) {
					double dx = radius - (x + (sx + 0.5) / 4);
					double dy = radius - (y + (sy + 0.5) / 4);

					inside += dx * dx + dy * dy <= (double)radius * radius;
				}
			}
			row[x] = ((Uint32)(inside * 255 / 16) << 24) | 0xffffff;
		}
	}
	tex = SDL_CreateTextureFromSurface(r, s);
	SDL_FreeSurface(s);
	if (!tex)
		return NULL;
	SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
	if (corners[next_corner].tex)
		SDL_DestroyTexture(corners[next_corner].tex);
	corners[next_corner].tex = tex;
	corners[next_corner].radius = radius;
	next_corner = (next_corner + 1) % CORNERS;
	return tex;
}

static void fill_round(SDL_Renderer *r, const SDL_Rect *rect, SDL_Color c, int radius)
{
	SDL_Texture *tex;

	if (radius > rect->w / 2)
		radius = rect->w / 2;
	if (radius > rect->h / 2)
		radius = rect->h / 2;
	SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 0xff);
	tex = radius >= 2 ? corner_texture(r, radius) : NULL;
	if (!tex) {
		SDL_RenderFillRect(r, rect);
		return;
	}
	SDL_Rect parts[3] = {
		{ rect->x + radius, rect->y, rect->w - 2 * radius, rect->h },
		{ rect->x, rect->y + radius, radius, rect->h - 2 * radius },
		{ rect->x + rect->w - radius, rect->y + radius, radius, rect->h - 2 * radius },
	};
	SDL_RenderFillRects(r, parts, 3);
	SDL_SetTextureColorMod(tex, c.r, c.g, c.b);
	for (int i = 0; i < 4; i++) {
		SDL_Rect dst = { i % 2 ? rect->x + rect->w - radius : rect->x,
				 i / 2 ? rect->y + rect->h - radius : rect->y, radius, radius };

		SDL_RenderCopyEx(r, tex, NULL, &dst, 0, NULL,
				 (i % 2 ? SDL_FLIP_HORIZONTAL : 0) | (i / 2 ? SDL_FLIP_VERTICAL : 0));
	}
}

void ui_fill(SDL_Renderer *r, const SDL_Rect *rect, SDL_Color color)
{
	fill_round(r, rect, color, theme_unit * ui_theme.radius / 10);
}

void ui_bar(SDL_Renderer *r, const SDL_Rect *track, double fraction)
{
	/* With handles the track is a thin rounded line and the handle carries the touch target's height. */
	SDL_Rect line = *track;
	SDL_Rect fill;
	int knob = track->h;

	bool empty = fraction < 0;

	if (fraction < 0)
		fraction = 0;
	if (fraction > 1)
		fraction = 1;
	if (ui_theme.handles) {
		line.h = track->h / 3;
		line.y += (track->h - line.h) / 2;
	}
	fill = line;
	fill.w = (int)(line.w * fraction);
	if (!ui_theme.handles) {
		ui_fill(r, &line, ui_theme.surface);
		if (fill.w > 0)
			ui_fill(r, &fill, ui_theme.accent);
		return;
	}
	fill_round(r, &line, ui_theme.surface, line.h / 2);
	if (empty)
		return;
	/* The handle's centre runs from one end of the line to the other, kept inside it. */
	int cx = line.x + knob / 2 + (int)((line.w - knob) * fraction);
	SDL_Rect handle = { cx - knob / 2, track->y, knob, knob };

	fill.w = cx - line.x;
	if (fill.w > line.h)
		fill_round(r, &fill, ui_theme.accent, line.h / 2);
	fill_round(r, &handle, ui_theme.text, knob / 2);
}

void ui_free(void)
{
	for (int i = 0; i < CORNERS; i++) {
		if (corners[i].tex)
			SDL_DestroyTexture(corners[i].tex);
		corners[i].tex = NULL;
	}
}

void ui_button_draw(const struct ui_button *b, SDL_Renderer *r)
{
	ui_fill(r, &b->rect, b->pressed ? ui_theme.raised : ui_theme.surface);
	ui_label_draw_centered(&b->label, r, &b->rect);
}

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

	ui_label_draw(&s->caption, r, s->rect.x, s->rect.y);
	ui_bar(r, &track, s->value / 100.0);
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
	ui_fill(r, &o->box, ui_theme.surface);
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

	ui_fill(r, &box, ui_theme.surface);
	if (c->checked)
		ui_fill(r, &mark, ui_theme.accent);
	ui_label_draw(&c->caption, r, box.x + side + side / 2, c->rect.y + (c->rect.h - c->caption.h) / 2);
}
