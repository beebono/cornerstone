/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_SYSFS_H
#define CORNERSTONE_SYSFS_H

#include <stdbool.h>
#include <stddef.h>

#define SYSFS_PATH_MAX 256

/* Every path goes through sysfs_resolve() or sysfs_glob(), which prepend
 * $CORNERSTONE_SYSROOT so the host build can run against a fake tree. */
void sysfs_init(void);
bool sysfs_resolve(char *out, size_t n, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));
int sysfs_glob(const char *pattern, char out[][SYSFS_PATH_MAX], int cap);

bool sysfs_read_long(const char *resolved, long *value);
bool sysfs_read_str(const char *resolved, char *out, size_t n);
bool sysfs_write_long(const char *resolved, long value);

/* mkdir -p; the path is modified while it runs and restored. */
void sysfs_make_dirs(char *resolved);

#endif
