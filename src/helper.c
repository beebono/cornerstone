/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "helper.h"

#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

extern char **environ;

void helper_init(void)
{
	/* Nobody waits for helpers; let the kernel reap them. */
	signal(SIGCHLD, SIG_IGN);
}

const char *helper_path(void)
{
	const char *bin = getenv("CORNERSTONE_HELPER");

	return bin && *bin ? bin : "cornerstone-helper";
}

void helper_run(const char *cmd, const char *arg1, const char *arg2)
{
	char *argv[] = { (char *)helper_path(), (char *)cmd,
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

int helper_spawn_piped(char *const argv[], pid_t *pid)
{
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attr;
	sigset_t defaults;
	int fds[2];
	int err;

	if (pipe2(fds, O_CLOEXEC) != 0)
		return -1;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
	posix_spawnattr_init(&attr);
	sigemptyset(&defaults);
	sigaddset(&defaults, SIGCHLD);
	posix_spawnattr_setsigdefault(&attr, &defaults);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);
	err = posix_spawnp(pid, argv[0], &actions, &attr, argv, environ);
	posix_spawnattr_destroy(&attr);
	posix_spawn_file_actions_destroy(&actions);
	close(fds[1]);
	if (err) {
		fprintf(stderr, "%s: %s\n", argv[0], strerror(err));
		close(fds[0]);
		return -1;
	}
	return fds[0];
}

char *helper_read_all(int fd, size_t cap)
{
	char *out = malloc(cap);
	char spill[512];
	size_t len = 0;
	ssize_t got;

	while (out && len < cap - 1 && (got = read(fd, out + len, cap - 1 - len)) > 0)
		len += (size_t)got;
	/* Keep reading so the writer isn't left blocked on a full pipe. */
	while (read(fd, spill, sizeof(spill)) > 0)
		;
	close(fd);
	if (out)
		out[len] = '\0';
	return out;
}
