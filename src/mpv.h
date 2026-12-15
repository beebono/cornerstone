/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_MPV_H
#define CORNERSTONE_MPV_H

#include <stdbool.h>
#include <stddef.h>

#include <SDL.h>

#define MPV_TITLE_MAX 128
#define MPV_PATH_MAX 768
#define MPV_ARGS_MAX 12
#define MPV_ARG_LEN 320

/* What mpv last reported. Copied out under a lock with mpv_state(). */
struct mpv_state {
	/* Connected to a running mpv. */
	bool running;
	/* Nothing loaded. */
	bool idle;
	bool paused;
	double pos, duration;
	int volume;
	int playlist_pos, playlist_count;
	/* Goes up each time a file fails to load or play. */
	int errors;
	char title[MPV_TITLE_MAX];
	char path[MPV_PATH_MAX];
};

/* One mpv process without a window, driven over its JSON IPC socket.
 * A reader thread keeps the state current and pushes the SDL event `event`
 * whenever something worth redrawing changed. Zero-initialise, then mpv_init(). */
struct mpv {
	char sock[108];
	Uint32 event;
	/* Optional: pushed when a script in mpv reports a touch on its window
	 * (script-message cornerstone-touch). */
	Uint32 touch_event;
	SDL_mutex *lock;
	int fd;
	bool starting;
	/* False while nobody is looking: mpv is then told to quit once it runs idle. */
	bool watched;
	/* While on, a random other track is moved up to play next each time one starts. */
	bool shuffle;
	int asked_count;
	/* The one track shuffle has out of place: its own index and where it is now; -1 for none. */
	int moved_from, moved_at;
	/* List indexes of the current track and the one played before it. */
	int playing, played_before;
	struct mpv_state st;
};

/* name is the socket's file name under /run/cornerstone. Safe to call again. */
void mpv_init(struct mpv *m, const char *name);
/* Attaches to an mpv already on the socket, or starts one with these extra
 * arguments (NULL-terminated, at most MPV_ARGS_MAX). Returns at once; the event
 * arrives when it is connected or has failed. */
void mpv_start(struct mpv *m, const char *const extra[]);
/* Waits up to timeout_ms for a start in progress. Returns true when connected. */
bool mpv_wait(struct mpv *m, int timeout_ms);
void mpv_state(struct mpv *m, struct mpv_state *out);
/* Sends one command; the text is the JSON array, e.g. "[\"cycle\",\"pause\"]". */
void mpv_send(struct mpv *m, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Writes s as a JSON string, quotes included. */
void mpv_quote(char *out, size_t n, const char *s);
/* Reports the play position (one event a second) only while on. */
void mpv_watch(struct mpv *m, bool on);
/* Shuffle picks the next track at random, never the current or the one before it. */
void mpv_shuffle(struct mpv *m, bool on);
void mpv_quit(struct mpv *m);

#endif
