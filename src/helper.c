/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "helper.h"

#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

void helper_init(void)
{
	/* Nobody waits for helpers; let the kernel reap them. */
	signal(SIGCHLD, SIG_IGN);
}

void helper_run(const char *cmd, const char *arg1, const char *arg2)
{
	const char *bin = getenv("CORNERSTONE_HELPER");
	char *argv[] = { (char *)(bin && *bin ? bin : "cornerstone-helper"), (char *)cmd,
			 (char *)arg1, (char *)arg2, NULL };
	posix_spawnattr_t attr;
	sigset_t defaults;
	pid_t pid;

	if (posix_spawnattr_init(&attr) != 0)
		return;
	sigemptyset(&defaults);
	sigaddset(&defaults, SIGCHLD);
	posix_spawnattr_setsigdefault(&attr, &defaults);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);

	int err = posix_spawnp(&pid, argv[0], NULL, &attr, argv, environ);
	if (err)
		fprintf(stderr, "%s %s: %s\n", argv[0], cmd, strerror(err));
	posix_spawnattr_destroy(&attr);
}
