/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_HELPER_H
#define CORNERSTONE_HELPER_H

/* Starts cornerstone-helper (or $CORNERSTONE_HELPER) without waiting for it. */
void helper_init(void);
void helper_run(const char *cmd, const char *arg1, const char *arg2);

#endif
