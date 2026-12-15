/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sysfs.h"

#include <glob.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static char root[SYSFS_PATH_MAX];

void sysfs_init(void)
{
	const char *r = getenv("CORNERSTONE_SYSROOT");

	snprintf(root, sizeof(root), "%s", r ? r : "");
}

bool sysfs_resolve(char *out, size_t n, const char *fmt, ...)
{
	va_list ap;
	int len = snprintf(out, n, "%s", root);

	if (len < 0 || (size_t)len >= n)
		return false;
	va_start(ap, fmt);
	int rest = vsnprintf(out + len, n - len, fmt, ap);
	va_end(ap);
	return rest >= 0 && (size_t)rest < n - len;
}

int sysfs_glob(const char *pattern, char out[][SYSFS_PATH_MAX], int cap)
{
	char full[SYSFS_PATH_MAX];
	glob_t g;
	int count = 0;

	if (!sysfs_resolve(full, sizeof(full), "%s", pattern))
		return 0;
	if (glob(full, 0, NULL, &g) == 0) {
		for (size_t i = 0; i < g.gl_pathc && count < cap; i++) {
			if (strlen(g.gl_pathv[i]) >= SYSFS_PATH_MAX)
				continue;
			strcpy(out[count++], g.gl_pathv[i]);
		}
	}
	globfree(&g);
	return count;
}

bool sysfs_read_str(const char *resolved, char *out, size_t n)
{
	FILE *f = fopen(resolved, "re");

	if (!f)
		return false;
	bool ok = fgets(out, (int)n, f) != NULL;
	fclose(f);
	if (ok)
		out[strcspn(out, "\n")] = '\0';
	return ok;
}

bool sysfs_read_long(const char *resolved, long *value)
{
	char buf[32];
	char *end;

	if (!sysfs_read_str(resolved, buf, sizeof(buf)))
		return false;
	long v = strtol(buf, &end, 10);
	if (end == buf)
		return false;
	*value = v;
	return true;
}

bool sysfs_write_long(const char *resolved, long value)
{
	FILE *f = fopen(resolved, "we");

	if (!f)
		return false;
	bool ok = fprintf(f, "%ld\n", value) > 0;
	return fclose(f) == 0 && ok;
}

void sysfs_make_dirs(char *resolved)
{
	for (char *p = resolved + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		mkdir(resolved, 0755);
		*p = '/';
	}
	mkdir(resolved, 0755);
}
