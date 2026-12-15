/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_BACKLIGHT_H
#define CORNERSTONE_BACKLIGHT_H

#include <stdbool.h>

#include "sysfs.h"

struct backlight {
	char brightness[SYSFS_PATH_MAX];
	long max;
	long saved;
	long target;
	bool present;
	bool dimmed;
};

/* name is the /sys/class/backlight entry, e.g. $DEVICE_SECOND_SCREEN_BACKLIGHT. */
void backlight_init(struct backlight *b, const char *name);
void backlight_dim(struct backlight *b, int percent);
void backlight_restore(struct backlight *b);

#endif
