/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "mpv.h"

#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "sysfs.h"

extern char **environ;

/* Ids for observe_property; mpv sends them back with each change. */
enum { P_TITLE = 1, P_PAUSE, P_DURATION, P_PLAYLIST_POS, P_PLAYLIST_COUNT, P_IDLE, P_VOLUME, P_PATH, P_TIME };

static const char *const observed[] = {
	[P_TITLE] = "media-title",	 [P_PAUSE] = "pause",		     [P_DURATION] = "duration",
	[P_PLAYLIST_POS] = "playlist-pos", [P_PLAYLIST_COUNT] = "playlist-count", [P_IDLE] = "idle-active",
	[P_VOLUME] = "volume",		 [P_PATH] = "path",
};

static void forget_shuffle(struct mpv *m)
{
	m->moved_from = m->moved_at = m->playing = m->played_before = -1;
}

void mpv_init(struct mpv *m, const char *name)
{
	char path[SYSFS_PATH_MAX];

	if (m->lock)
		return;
	m->lock = SDL_CreateMutex();
	m->event = SDL_RegisterEvents(1);
	m->fd = -1;
	m->st.idle = true;
	forget_shuffle(m);
	srand((unsigned)time(NULL));
	sysfs_resolve(path, sizeof(path), "/run/cornerstone");
	sysfs_make_dirs(path);
	/* A path too long for a socket address is left empty; starting then fails. */
	if (strlen(path) + strlen(name) + 1 < sizeof(m->sock)) {
		strcpy(m->sock, path);
		strcat(m->sock, "/");
		strcat(m->sock, name);
	}
}

void mpv_quote(char *out, size_t n, const char *s)
{
	size_t o = 0;

	if (n < 3) {
		if (n)
			out[0] = '\0';
		return;
	}
	out[o++] = '"';
	for (; *s && o + 8 < n; s++) {
		unsigned char c = (unsigned char)*s;

		if (c == '"' || c == '\\') {
			out[o++] = '\\';
			out[o++] = (char)c;
		} else if (c < 0x20) {
			o += (size_t)snprintf(out + o, 7, "\\u%04x", c);
		} else {
			out[o++] = (char)c;
		}
	}
	out[o++] = '"';
	out[o] = '\0';
}

static void send_locked(struct mpv *m, const char *json)
{
	char line[MPV_PATH_MAX * 2 + 64];
	int len = snprintf(line, sizeof(line), "{\"command\":%s}\n", json);

	if (m->fd >= 0 && len > 0 && (size_t)len < sizeof(line))
		send(m->fd, line, (size_t)len, MSG_NOSIGNAL);
}

void mpv_send(struct mpv *m, const char *fmt, ...)
{
	char json[MPV_PATH_MAX * 2 + 32];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(json, sizeof(json), fmt, ap);
	va_end(ap);
	SDL_LockMutex(m->lock);
	send_locked(m, json);
	SDL_UnlockMutex(m->lock);
}

static void notify(struct mpv *m)
{
	SDL_Event ev = { 0 };

	ev.type = m->event;
	SDL_PushEvent(&ev);
}

static int hex4(const char *s)
{
	int v = 0;

	for (int i = 0; i < 4; i++) {
		char c = s[i];

		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= c - '0';
		else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f')
			v |= (c | 0x20) - 'a' + 10;
		else
			return -1;
	}
	return v;
}

static size_t put_utf8(char *out, long cp)
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		out[0] = (char)(0xc0 | (cp >> 6));
		out[1] = (char)(0x80 | (cp & 0x3f));
		return 2;
	}
	if (cp < 0x10000) {
		out[0] = (char)(0xe0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
		out[2] = (char)(0x80 | (cp & 0x3f));
		return 3;
	}
	out[0] = (char)(0xf0 | (cp >> 18));
	out[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
	out[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
	out[3] = (char)(0x80 | (cp & 0x3f));
	return 4;
}

/* Decodes the JSON string starting at the opening quote; anything else gives "". */
static void json_string(const char *s, char *out, size_t n)
{
	size_t o = 0;

	out[0] = '\0';
	if (*s != '"')
		return;
	for (s++; *s && *s != '"' && o + 5 < n; s++) {
		long cp;

		if (*s != '\\') {
			out[o++] = *s;
			continue;
		}
		s++;
		switch (*s) {
		case 'n':
		case 'r':
		case 't':
		case 'b':
		case 'f':
			out[o++] = ' ';
			break;
		case 'u':
			cp = hex4(s + 1);
			if (cp < 0)
				goto done;
			s += 4;
			if (cp >= 0xd800 && cp < 0xdc00 && s[1] == '\\' && s[2] == 'u' && hex4(s + 3) >= 0xdc00) {
				cp = 0x10000 + ((cp - 0xd800) << 10) + (hex4(s + 3) - 0xdc00);
				s += 6;
			}
			o += put_utf8(out + o, cp < 0x20 ? ' ' : cp);
			break;
		case '\0':
			goto done;
		default:
			out[o++] = *s;
		}
	}
done:
	/* Don't leave half of a multi-byte character at a cut. */
	while (o > 0 && *s && *s != '"' && ((unsigned char)out[o - 1] & 0x80)) {
		bool lead = ((unsigned char)out[o - 1] & 0xc0) == 0xc0;

		o--;
		if (lead)
			break;
	}
	out[o] = '\0';
}

/* Start of the value for a top-level key. A quoted key can't turn up inside a
 * string value, where every quote is escaped. */
static const char *value_of(const char *line, const char *key)
{
	const char *p = strstr(line, key);

	if (!p)
		return NULL;
	p += strlen(key);
	while (*p == ' ')
		p++;
	if (*p != ':')
		return NULL;
	for (p++; *p == ' '; p++)
		;
	return p;
}

/* Request ids for the two answers shuffle needs, asked for in this order. */
enum { ASK_COUNT = 71, ASK_POS };

static void ask_position(struct mpv *m)
{
	char line[160];
	int len = snprintf(line, sizeof(line),
			   "{\"command\":[\"get_property\",\"playlist-count\"],\"request_id\":%d}\n"
			   "{\"command\":[\"get_property\",\"playlist-pos\"],\"request_id\":%d}\n",
			   ASK_COUNT, ASK_POS);

	if (m->fd >= 0)
		send(m->fd, line, (size_t)len, MSG_NOSIGNAL);
}

/* Puts the track shuffle moved back where it came from, so the list is in its
 * own order again. Returns where the track at `pos` is afterwards. */
static int unshuffle(struct mpv *m, int pos)
{
	int from = m->moved_from, at = m->moved_at;
	char json[64];

	if (from < 0)
		return pos;
	/* mpv puts a track moved down the list just before the index named. */
	snprintf(json, sizeof(json), "[\"playlist-move\",%d,%d]", at, at < from ? from + 1 : from);
	send_locked(m, json);
	m->moved_from = m->moved_at = -1;
	if (pos == at)
		return from;
	if (pos > at)
		pos--;
	return pos >= from ? pos + 1 : pos;
}

/* Moves a random track to just after the current one, so that both mpv moving on
 * by itself and "next" land on it. Only that one track is ever out of place. The
 * current track and the one played before it are never picked. */
static void queue_random(struct mpv *m, int count, int pos)
{
	char json[64];
	int pick;

	if (count < 2 || pos < 0 || pos >= count) {
		forget_shuffle(m);
		return;
	}
	pos = unshuffle(m, pos);
	if (pos != m->playing) {
		m->played_before = m->playing;
		m->playing = pos;
	}
	do
		pick = rand() % count;
	while (pick == pos || (count > 2 && pick == m->played_before));
	if (pick == pos + 1)
		return;
	snprintf(json, sizeof(json), "[\"playlist-move\",%d,%d]", pick, pos + 1);
	send_locked(m, json);
	m->moved_from = pick;
	m->moved_at = pick < pos ? pos : pos + 1;
}

static void take_reply(struct mpv *m, const char *line)
{
	const char *id = value_of(line, "\"request_id\"");
	const char *data = value_of(line, "\"data\"");

	if (!id || !data)
		return;
	SDL_LockMutex(m->lock);
	if (atoi(id) == ASK_COUNT)
		m->asked_count = atoi(data);
	else if (atoi(id) == ASK_POS && m->shuffle)
		queue_random(m, m->asked_count, atoi(data));
	SDL_UnlockMutex(m->lock);
}

/* Handles one line from mpv. Returns true when the UI should redraw. */
static bool take_line(struct mpv *m, const char *line)
{
	const char *id = value_of(line, "\"id\"");
	const char *data = value_of(line, "\"data\"");
	struct mpv_state *st = &m->st;
	bool redraw = true;
	double num;

	if (strstr(line, "\"client-message\"")) {
		if (m->touch_event && strstr(line, "\"cornerstone-touch\"")) {
			SDL_Event ev = { 0 };

			ev.type = m->touch_event;
			SDL_PushEvent(&ev);
		}
		return false;
	}
	if (strstr(line, "\"end-file\"")) {
		const char *reason = value_of(line, "\"reason\"");

		if (!reason || strncmp(reason, "\"error\"", 7) != 0)
			return false;
		SDL_LockMutex(m->lock);
		m->st.errors++;
		SDL_UnlockMutex(m->lock);
		return true;
	}
	if (strstr(line, "\"file-loaded\"")) {
		SDL_LockMutex(m->lock);
		if (m->shuffle)
			ask_position(m);
		SDL_UnlockMutex(m->lock);
		return false;
	}
	if (!strstr(line, "\"property-change\"") || !id) {
		take_reply(m, line);
		return false;
	}
	if (!data)
		data = "null";
	num = strtod(data, NULL);

	SDL_LockMutex(m->lock);
	switch (atoi(id)) {
	case P_TITLE:
		json_string(data, st->title, sizeof(st->title));
		break;
	case P_PATH:
		json_string(data, st->path, sizeof(st->path));
		break;
	case P_PAUSE:
		st->paused = strncmp(data, "true", 4) == 0;
		break;
	case P_DURATION:
		st->duration = num;
		break;
	case P_PLAYLIST_POS:
		st->playlist_pos = (int)num;
		break;
	case P_PLAYLIST_COUNT:
		st->playlist_count = (int)num;
		break;
	case P_VOLUME:
		st->volume = (int)(num + 0.5);
		break;
	case P_IDLE:
		st->idle = strncmp(data, "true", 4) == 0;
		if (st->idle) {
			st->pos = st->duration = 0;
			/* The list is gone, and what shuffle knew about it with it. */
			forget_shuffle(m);
			if (!m->watched)
				send_locked(m, "[\"quit\"]");
		}
		break;
	case P_TIME:
		/* mpv reports this many times a second; the display shows whole seconds. */
		redraw = (long)num != (long)st->pos;
		st->pos = num;
		break;
	default:
		redraw = false;
	}
	SDL_UnlockMutex(m->lock);
	return redraw;
}

static int try_connect(const char *path)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

	if (fd < 0)
		return -1;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

struct start {
	struct mpv *m;
	char extra[MPV_ARGS_MAX][MPV_ARG_LEN];
	int count;
};

static void spawn_mpv(struct start *s)
{
	char ipc[160];
	char *argv[MPV_ARGS_MAX + 8] = { "mpv", "--no-terminal", "--idle=yes", "--input-gamepad=no",
					 "--input-default-bindings=no", ipc };
	posix_spawnattr_t attr;
	sigset_t defaults;
	int n = 6;
	pid_t pid;
	int err;

	for (int i = 0; i < s->count; i++)
		argv[n++] = s->extra[i];
	argv[n] = NULL;
	snprintf(ipc, sizeof(ipc), "--input-ipc-server=%s", s->m->sock);
	unlink(s->m->sock);
	posix_spawnattr_init(&attr);
	sigemptyset(&defaults);
	sigaddset(&defaults, SIGCHLD);
	posix_spawnattr_setsigdefault(&attr, &defaults);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);
	err = posix_spawnp(&pid, argv[0], NULL, &attr, argv, environ);
	posix_spawnattr_destroy(&attr);
	if (err)
		fprintf(stderr, "mpv: %s\n", strerror(err));
}

static int reader(void *data)
{
	struct start *s = data;
	struct mpv *m = s->m;
	char buf[4096];
	size_t len = 0;
	ssize_t got;
	int fd = try_connect(m->sock);

	if (fd < 0) {
		spawn_mpv(s);
		/* The socket appears a moment after mpv starts. */
		for (int i = 0; i < 100 && fd < 0; i++) {
			SDL_Delay(50);
			fd = try_connect(m->sock);
		}
	}
	free(s);

	SDL_LockMutex(m->lock);
	m->fd = fd;
	m->starting = false;
	m->st = (struct mpv_state){ .running = fd >= 0, .idle = true, .errors = m->st.errors };
	forget_shuffle(m);
	for (int i = P_TITLE; i <= P_PATH && fd >= 0; i++) {
		snprintf(buf, sizeof(buf), "[\"observe_property\",%d,\"%s\"]", i, observed[i]);
		send_locked(m, buf);
	}
	if (m->watched) {
		snprintf(buf, sizeof(buf), "[\"observe_property\",%d,\"time-pos\"]", P_TIME);
		send_locked(m, buf);
	}
	SDL_UnlockMutex(m->lock);
	notify(m);
	if (fd < 0)
		return 0;

	while (len < sizeof(buf) - 1 && (got = read(fd, buf + len, sizeof(buf) - 1 - len)) > 0) {
		bool redraw = false;
		char *line = buf, *end;

		len += (size_t)got;
		buf[len] = '\0';
		while ((end = strchr(line, '\n'))) {
			*end = '\0';
			redraw |= take_line(m, line);
			line = end + 1;
		}
		len = strlen(line);
		/* A line longer than the buffer can only be dropped. */
		if (len >= sizeof(buf) - 1)
			len = 0;
		memmove(buf, line, len);
		if (redraw)
			notify(m);
	}

	SDL_LockMutex(m->lock);
	close(fd);
	m->fd = -1;
	m->st = (struct mpv_state){ .idle = true, .errors = m->st.errors };
	SDL_UnlockMutex(m->lock);
	notify(m);
	return 0;
}

void mpv_start(struct mpv *m, const char *const extra[])
{
	struct start *s;
	bool busy;

	SDL_LockMutex(m->lock);
	busy = m->starting || m->fd >= 0;
	if (!busy)
		m->starting = true;
	SDL_UnlockMutex(m->lock);
	if (busy)
		return;
	s = calloc(1, sizeof(*s));
	if (s) {
		SDL_Thread *t;

		s->m = m;
		for (; extra && extra[s->count] && s->count < MPV_ARGS_MAX; s->count++)
			snprintf(s->extra[s->count], MPV_ARG_LEN, "%s", extra[s->count]);
		t = SDL_CreateThread(reader, "mpv", s);
		if (t) {
			SDL_DetachThread(t);
			return;
		}
		free(s);
	}
	SDL_LockMutex(m->lock);
	m->starting = false;
	SDL_UnlockMutex(m->lock);
}

bool mpv_wait(struct mpv *m, int timeout_ms)
{
	for (;;) {
		bool starting, up;

		SDL_LockMutex(m->lock);
		starting = m->starting;
		up = m->fd >= 0;
		SDL_UnlockMutex(m->lock);
		if (up || !starting || timeout_ms <= 0)
			return up;
		SDL_Delay(10);
		timeout_ms -= 10;
	}
}

void mpv_state(struct mpv *m, struct mpv_state *out)
{
	SDL_LockMutex(m->lock);
	*out = m->st;
	SDL_UnlockMutex(m->lock);
}

void mpv_watch(struct mpv *m, bool on)
{
	char json[64];

	SDL_LockMutex(m->lock);
	if (m->watched != on) {
		m->watched = on;
		if (on)
			snprintf(json, sizeof(json), "[\"observe_property\",%d,\"time-pos\"]", P_TIME);
		else
			snprintf(json, sizeof(json), "[\"unobserve_property\",%d]", P_TIME);
		send_locked(m, json);
		/* Left running with nothing loaded and nobody looking: let it go. */
		if (!on && m->st.idle)
			send_locked(m, "[\"quit\"]");
	}
	SDL_UnlockMutex(m->lock);
}

void mpv_shuffle(struct mpv *m, bool on)
{
	SDL_LockMutex(m->lock);
	m->shuffle = on;
	if (on && !m->st.idle)
		ask_position(m);
	else if (!on)
		unshuffle(m, 0);
	SDL_UnlockMutex(m->lock);
}

void mpv_quit(struct mpv *m)
{
	if (m->lock)
		mpv_send(m, "[\"quit\"]");
}
