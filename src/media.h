/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_MEDIA_H
#define CORNERSTONE_MEDIA_H

#include <stdbool.h>
#include <stddef.h>

#define MEDIA_MAX 12
#define MEDIA_PATH_MAX 512

struct media_entry {
	char label[64];
	char path[MEDIA_PATH_MAX];
	bool pdf;
};

/* Things to read for the running game: what EmulationStation scraped into
 * gamelist.xml (manual, map, images), then any image or PDF the user put in
 * /storage/.config/cornerstone/reader/<game>/ ("General" outside a game).
 * Returns the number of entries; name receives the game name. */
int media_find(struct media_entry *out, int cap, char *name, size_t n);

/* The folder media_find() also looks in, for telling the user where to add files. */
void media_folder(const char *name, char *dir, size_t n);

#endif
