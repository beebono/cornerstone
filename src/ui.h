/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_UI_H
#define CORNERSTONE_UI_H

#include <stdbool.h>

#include <SDL.h>
#include <SDL_ttf.h>

#define UI_TEXT_MAX 64

/* A line of text with its texture cached; re-rendered only when the text changes. */
struct ui_label {
	SDL_Texture *tex;
	char text[UI_TEXT_MAX];
	int w, h;
};

struct ui_button {
	SDL_Rect rect;
	struct ui_label label;
	bool pressed;
};

/* Returns true when the text changed and the caller needs to redraw. */
bool ui_label_set(struct ui_label *l, SDL_Renderer *r, TTF_Font *font, SDL_Color color, const char *fmt, ...)
	__attribute__((format(printf, 5, 6)));
/* Sets plain text, cut short with "..." when it is wider than max_w pixels. */
void ui_label_set_fit(struct ui_label *l, SDL_Renderer *r, TTF_Font *font, SDL_Color color, int max_w,
		      const char *text);
void ui_label_draw(const struct ui_label *l, SDL_Renderer *r, int x, int y);
void ui_label_draw_centered(const struct ui_label *l, SDL_Renderer *r, const SDL_Rect *in);
void ui_label_free(struct ui_label *l);

/* Whole rect is the touch target; the track is drawn in its lower part. */
struct ui_slider {
	SDL_Rect rect;
	struct ui_label caption;
	int value;
	int min;
};

/* Caption on the left, a value box on the right; its halves step back and forward. */
struct ui_option {
	SDL_Rect rect;
	SDL_Rect box;
	struct ui_label caption;
	struct ui_label value;
};

struct ui_check {
	SDL_Rect rect;
	struct ui_label caption;
	bool checked;
};

extern const SDL_Color ui_text;
extern const SDL_Color ui_muted;

bool ui_hit(const SDL_Rect *rect, int x, int y);
void ui_button_draw(const struct ui_button *b, SDL_Renderer *r);

int ui_slider_value_at(const struct ui_slider *s, int x);
void ui_slider_draw(const struct ui_slider *s, SDL_Renderer *r);

void ui_check_draw(const struct ui_check *c, SDL_Renderer *r);

/* Returns -1 or +1 for a tap on the value box, 0 otherwise. */
int ui_option_hit(const struct ui_option *o, int x, int y);
void ui_option_draw(const struct ui_option *o, SDL_Renderer *r);

#endif
