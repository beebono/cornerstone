/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "settings.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define SYSTEM_CFG "/storage/.config/system/configs/system.cfg"
#define ES_CFG "/storage/.emulationstation/es_settings.cfg"

void settings_init(struct settings *s)
{
	memset(s, 0, sizeof(*s));
	sysfs_resolve(s->path, sizeof(s->path), SYSTEM_CFG);
	sysfs_resolve(s->es_path, sizeof(s->es_path), ES_CFG);
}

static void take(char *dst, const char *line, const char *key)
{
	size_t n = strlen(key);

	if (strncmp(line, key, n) == 0 && line[n] == '=')
		snprintf(dst, SETTINGS_VALUE_MAX, "%s", line + n + 1);
}

static bool changed_since(const char *path, struct timespec *seen)
{
	struct stat st;

	if (stat(path, &st) != 0)
		return false;
	if (st.st_mtim.tv_sec == seen->tv_sec && st.st_mtim.tv_nsec == seen->tv_nsec)
		return false;
	*seen = st.st_mtim;
	return true;
}

static bool refresh_system(struct settings *s)
{
	char line[512];
	FILE *f;

	if (!changed_since(s->path, &s->mtime) || !(f = fopen(s->path, "re")))
		return false;
	s->volume[0] = s->fan[0] = s->dim_seconds[0] = s->dim_percent[0] = s->brightness_linked[0] = s->theme[0] = '\0';
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		take(s->volume, line, "audio.volume");
		take(s->fan, line, "cooling.profile");
		take(s->dim_seconds, line, "cornerstone.dim.seconds");
		take(s->dim_percent, line, "cornerstone.dim.percent");
		take(s->brightness_linked, line, "cornerstone.brightness.linked");
		take(s->theme, line, "cornerstone.theme");
	}
	fclose(f);
	return true;
}

/* es_settings.cfg holds one <bool name="..." value="..." /> element per line. */
static bool refresh_es(struct settings *s)
{
	char line[512];
	FILE *f;

	if (!changed_since(s->es_path, &s->es_mtime) || !(f = fopen(s->es_path, "re")))
		return false;
	s->clock12 = false;
	while (fgets(line, sizeof(line), f))
		if (strstr(line, "name=\"ClockMode12\""))
			s->clock12 = strstr(line, "value=\"true\"") != NULL;
	fclose(f);
	return true;
}

bool settings_refresh(struct settings *s)
{
	bool system = refresh_system(s);
	bool es = refresh_es(s);

	return system || es;
}
