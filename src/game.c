/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "game.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include "sysfs.h"

#define LAUNCHER "runemu.sh"

static bool ends_with_launcher(const char *arg)
{
	size_t len = strlen(arg);
	size_t n = sizeof(LAUNCHER) - 1;

	return len >= n && strcmp(arg + len - n, LAUNCHER) == 0 && (len == n || arg[len - n - 1] == '/');
}

/* cmdline is the NUL-separated argv: [shell] /usr/bin/runemu.sh <rom> -P <platform> ... */
static bool rom_from_cmdline(const char *path, char *rom, size_t n)
{
	char buf[2048];
	FILE *f = fopen(path, "re");
	size_t len;

	if (!f)
		return false;
	len = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[len] = '\0';

	for (size_t i = 0; i < len; i += strlen(buf + i) + 1) {
		const char *next = buf + i + strlen(buf + i) + 1;

		if (ends_with_launcher(buf + i) && next < buf + len && *next) {
			snprintf(rom, n, "%s", next);
			return true;
		}
	}
	return false;
}

bool game_current_rom(char *rom, size_t n)
{
	char path[SYSFS_PATH_MAX];
	struct dirent *e;
	bool found = false;
	DIR *d;

	if (!sysfs_resolve(path, sizeof(path), "/proc") || !(d = opendir(path)))
		return false;
	while (!found && (e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0]))
			continue;
		if (sysfs_resolve(path, sizeof(path), "/proc/%s/cmdline", e->d_name))
			found = rom_from_cmdline(path, rom, n);
	}
	closedir(d);
	return found;
}

void game_name(const char *rom, char *name, size_t n)
{
	const char *base = strrchr(rom, '/');
	char *dot;

	snprintf(name, n, "%s", base ? base + 1 : rom);
	dot = strrchr(name, '.');
	if (dot && dot != name)
		*dot = '\0';
}

void game_context_name(char *name, size_t n)
{
	char rom[1024];

	if (game_current_rom(rom, sizeof(rom)))
		game_name(rom, name, n);
	else
		snprintf(name, n, "General");
}
