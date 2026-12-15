/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_HELPER_H
#define CORNERSTONE_HELPER_H

#include <stddef.h>
#include <sys/types.h>

/* Starts cornerstone-helper (or $CORNERSTONE_HELPER) without waiting for it. */
void helper_init(void);
void helper_run(const char *cmd, const char *arg1, const char *arg2);

/* Runs argv with its stdout on a pipe and returns the read end, or -1. */
int helper_spawn_piped(char *const argv[], pid_t *pid);
/* Reads fd to its end and closes it. Returns up to cap - 1 bytes as a string
 * the caller frees; what doesn't fit is dropped. Blocks, so call it on a thread. */
char *helper_read_all(int fd, size_t cap);
/* The helper's own name or path, for argv[0]. */
const char *helper_path(void);

#endif
