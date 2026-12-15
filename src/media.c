/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "media.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "game.h"
#include "sysfs.h"

#define READER_DIR "/storage/.config/cornerstone/reader"
/* ES expands "~" in gamelist paths to its home directory. */
#define ES_HOME "/storage"
#define GAMELIST_MAX (16 * 1024 * 1024)

static const struct {
	const char *tag;
	const char *label;
} es_media[] = {
	{ "manual", "Manual" },   { "map", "Map" },		{ "magazine", "Magazine" },
	{ "image", "Image" },	  { "thumbnail", "Box" },	{ "boxart", "Box art" },
	{ "titleshot", "Title" }, { "fanart", "Fan art" },
};

static bool is_ext(const char *path, const char *ext)
{
	const char *dot = strrchr(path, '.');

	return dot && strcasecmp(dot + 1, ext) == 0;
}

static bool readable_media(const char *path, bool *pdf)
{
	*pdf = is_ext(path, "pdf");
	if (!*pdf && !is_ext(path, "png") && !is_ext(path, "jpg") && !is_ext(path, "jpeg"))
		return false;
	return access(path, R_OK) == 0;
}

static void add(struct media_entry *out, int cap, int *count, const char *label, const char *path)
{
	bool pdf;

	if (*count >= cap || strlen(path) >= MEDIA_PATH_MAX || !readable_media(path, &pdf))
		return;
	for (int i = 0; i < *count; i++)
		if (strcmp(out[i].path, path) == 0)
			return;
	snprintf(out[*count].label, sizeof(out[*count].label), "%s", label);
	strcpy(out[*count].path, path);
	out[*count].pdf = pdf;
	(*count)++;
}

/* Copies [s, end) with the five predefined XML entities decoded. */
static void xml_text(const char *s, const char *end, char *out, size_t n)
{
	static const struct {
		const char *entity;
		char ch;
	} entities[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
	size_t len = 0;

	while (s < end && len + 1 < n) {
		char ch = *s;
		size_t skip = 1;

		for (size_t i = 0; ch == '&' && i < sizeof(entities) / sizeof(*entities); i++) {
			size_t el = strlen(entities[i].entity);

			if ((size_t)(end - s) >= el && strncmp(s, entities[i].entity, el) == 0) {
				ch = entities[i].ch;
				skip = el;
				break;
			}
		}
		out[len++] = ch;
		s += skip;
	}
	out[len] = '\0';
}

/* Text of the first <tag>...</tag> inside [block, end). */
static bool tag_text(const char *block, const char *end, const char *tag, char *out, size_t n)
{
	char open[32], close[32];
	const char *s, *e;

	snprintf(open, sizeof(open), "<%s>", tag);
	snprintf(close, sizeof(close), "</%s>", tag);
	s = strstr(block, open);
	if (!s || s >= end)
		return false;
	s += strlen(open);
	e = strstr(s, close);
	if (!e || e > end)
		return false;
	xml_text(s, e, out, n);
	return true;
}

static void resolve(const char *dir, const char *value, char *out, size_t n)
{
	if (strncmp(value, "./", 2) == 0)
		snprintf(out, n, "%s/%s", dir, value + 2);
	else if (strncmp(value, "~/", 2) == 0)
		snprintf(out, n, ES_HOME "/%s", value + 2);
	else
		snprintf(out, n, "%s", value);
}

static char *read_file(const char *path)
{
	FILE *f = fopen(path, "re");
	char *buf = NULL;
	long size;

	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) > 0 && size < GAMELIST_MAX && (buf = malloc((size_t)size + 1))) {
		rewind(f);
		buf[fread(buf, 1, (size_t)size, f)] = '\0';
	}
	fclose(f);
	return buf;
}

/* gamelist.xml sits in the system's ROM folder; the ROM may be in a subfolder of it. */
static char *find_gamelist(const char *rom, char *dir, size_t n)
{
	char path[MEDIA_PATH_MAX + 16];

	if (strlen(rom) >= n)
		return NULL;
	strcpy(dir, rom);
	for (int depth = 0; depth < 4; depth++) {
		char *slash = strrchr(dir, '/');

		if (!slash || slash == dir)
			return NULL;
		*slash = '\0';
		snprintf(path, sizeof(path), "%s/gamelist.xml", dir);
		if (access(path, R_OK) == 0)
			return read_file(path);
	}
	return NULL;
}

static void add_scraped(struct media_entry *out, int cap, int *count, const char *rom)
{
	char dir[MEDIA_PATH_MAX], value[MEDIA_PATH_MAX], path[MEDIA_PATH_MAX * 2];
	char *xml = find_gamelist(rom, dir, sizeof(dir));

	if (!xml)
		return;
	for (char *game = strstr(xml, "<game"); game; game = strstr(game + 1, "<game")) {
		char *end;

		/* Not <gameList>. */
		if (game[5] != '>' && game[5] != ' ')
			continue;
		end = strstr(game, "</game>");
		if (!end)
			break;
		if (!tag_text(game, end, "path", value, sizeof(value)))
			continue;
		resolve(dir, value, path, sizeof(path));
		if (strcmp(path, rom) != 0)
			continue;
		for (size_t i = 0; i < sizeof(es_media) / sizeof(*es_media); i++) {
			if (!tag_text(game, end, es_media[i].tag, value, sizeof(value)) || !*value)
				continue;
			resolve(dir, value, path, sizeof(path));
			add(out, cap, count, es_media[i].label, path);
		}
		break;
	}
	free(xml);
}

void media_folder(const char *name, char *dir, size_t n)
{
	if (!sysfs_resolve(dir, n, READER_DIR "/%s", name))
		dir[0] = '\0';
}

static void add_folder(struct media_entry *out, int cap, int *count, const char *name)
{
	char dir[SYSFS_PATH_MAX], path[SYSFS_PATH_MAX + 260];
	struct dirent **files;
	int n;

	media_folder(name, dir, sizeof(dir));
	if (!*dir)
		return;
	sysfs_make_dirs(dir);
	n = scandir(dir, &files, NULL, alphasort);
	for (int i = 0; i < n; i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, files[i]->d_name);
		add(out, cap, count, files[i]->d_name, path);
		free(files[i]);
	}
	if (n >= 0)
		free(files);
}

int media_find(struct media_entry *out, int cap, char *name, size_t n)
{
	char rom[1024];
	int count = 0;

	if (game_current_rom(rom, sizeof(rom))) {
		game_name(rom, name, n);
		add_scraped(out, cap, &count, rom);
	} else {
		snprintf(name, n, "General");
	}
	add_folder(out, cap, &count, name);
	return count;
}
