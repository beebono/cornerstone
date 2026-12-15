/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_METRICS_H
#define CORNERSTONE_METRICS_H

#include <stdbool.h>

#include "sysfs.h"

#define METRICS_MAX_POLICIES 8
#define METRICS_MAX_ZONES 32

struct metrics {
	/* Values; -1 means not available. */
	int cpu_percent;
	int cpu_mhz;
	int gpu_mhz;
	int temp_c;
	int battery_percent;

	/* Sources, found once by metrics_init(). */
	char cpu_freq[METRICS_MAX_POLICIES][SYSFS_PATH_MAX];
	int cpu_freq_count;
	char gpu_freq[1][SYSFS_PATH_MAX];
	int gpu_freq_count;
	char zones[METRICS_MAX_ZONES][SYSFS_PATH_MAX];
	int zone_count;
	char battery[1][SYSFS_PATH_MAX];
	int battery_count;
	char stat[SYSFS_PATH_MAX];

	unsigned long long prev_total;
	unsigned long long prev_idle;
	bool have_prev;
};

void metrics_init(struct metrics *m);
void metrics_poll(struct metrics *m);

#endif
