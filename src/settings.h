/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_SETTINGS_H
#define CORNERSTONE_SETTINGS_H

#include <stdbool.h>
#include <time.h>

#include "sysfs.h"

#define SETTINGS_VALUE_MAX 24

/* The few ROCKNIX system.cfg keys Cornerstone shows; empty string means unset.
 * clock12 comes from EmulationStation's own settings file. */
struct settings {
	char es_path[SYSFS_PATH_MAX];
	struct timespec es_mtime;
	bool clock12;

	char path[SYSFS_PATH_MAX];
	struct timespec mtime;
	char volume[SETTINGS_VALUE_MAX];
	char fan[SETTINGS_VALUE_MAX];
	char dim_seconds[SETTINGS_VALUE_MAX];
	char dim_percent[SETTINGS_VALUE_MAX];
	char brightness_linked[SETTINGS_VALUE_MAX];
	char theme[SETTINGS_VALUE_MAX];
};

void settings_init(struct settings *s);
/* Re-reads each file only when its mtime changed. Returns true when one did. */
bool settings_refresh(struct settings *s);

#endif
