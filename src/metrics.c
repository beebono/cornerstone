/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "metrics.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void metrics_init(struct metrics *m)
{
	memset(m, 0, sizeof(*m));
	m->cpu_percent = m->cpu_mhz = m->gpu_mhz = m->temp_c = m->battery_percent = -1;

	sysfs_resolve(m->stat, sizeof(m->stat), "/proc/stat");
	m->cpu_freq_count = sysfs_glob("/sys/devices/system/cpu/cpufreq/policy*/scaling_cur_freq",
				       m->cpu_freq, METRICS_MAX_POLICIES);
	const char *gpu = getenv("GPU_FREQ");

	if (gpu && *gpu && sysfs_resolve(m->gpu_freq[0], SYSFS_PATH_MAX, "%s/cur_freq", gpu))
		m->gpu_freq_count = 1;
	if (!m->gpu_freq_count)
		m->gpu_freq_count = sysfs_glob("/sys/class/devfreq/*gpu*/cur_freq", m->gpu_freq, 1);
	if (!m->gpu_freq_count)
		m->gpu_freq_count = sysfs_glob("/sys/class/devfreq/*mali*/cur_freq", m->gpu_freq, 1);
	m->zone_count = sysfs_glob("/sys/class/thermal/thermal_zone*/temp", m->zones, METRICS_MAX_ZONES);
	m->battery_count = sysfs_glob("/sys/class/power_supply/*/capacity", m->battery, 1);
}

static void poll_cpu(struct metrics *m)
{
	unsigned long long v[8] = { 0 };
	FILE *f = fopen(m->stat, "re");

	if (!f)
		return;
	int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
		       &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
	fclose(f);
	if (n < 4)
		return;

	unsigned long long total = 0;
	for (int i = 0; i < 8; i++)
		total += v[i];
	unsigned long long idle = v[3] + v[4];

	if (m->have_prev && total > m->prev_total) {
		unsigned long long dt = total - m->prev_total;
		unsigned long long di = idle - m->prev_idle;

		m->cpu_percent = (int)((dt - (di > dt ? dt : di)) * 100 / dt);
	}
	m->prev_total = total;
	m->prev_idle = idle;
	m->have_prev = true;
}

void metrics_poll(struct metrics *m)
{
	long v, best;

	poll_cpu(m);

	best = -1;
	for (int i = 0; i < m->cpu_freq_count; i++)
		if (sysfs_read_long(m->cpu_freq[i], &v) && v > best)
			best = v;
	m->cpu_mhz = best < 0 ? -1 : (int)(best / 1000);

	/* devfreq reports Hz, cpufreq reports kHz. */
	m->gpu_mhz = m->gpu_freq_count && sysfs_read_long(m->gpu_freq[0], &v) ? (int)(v / 1000000) : -1;

	best = -1;
	for (int i = 0; i < m->zone_count; i++)
		if (sysfs_read_long(m->zones[i], &v) && v > best)
			best = v;
	m->temp_c = best < 0 ? -1 : (int)(best / 1000);

	m->battery_percent = m->battery_count && sysfs_read_long(m->battery[0], &v) ? (int)v : -1;
}
