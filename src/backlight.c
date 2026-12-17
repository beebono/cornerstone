/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "backlight.h"

#include <string.h>

void backlight_init(struct backlight *b, const char *name)
{
	char max_path[SYSFS_PATH_MAX];

	memset(b, 0, sizeof(*b));
	if (!name || !*name)
		return;
	if (!sysfs_resolve(b->brightness, sizeof(b->brightness), "/sys/class/backlight/%s/brightness", name) ||
	    !sysfs_resolve(max_path, sizeof(max_path), "/sys/class/backlight/%s/max_brightness", name))
		return;
	b->present = sysfs_read_long(max_path, &b->max) && b->max > 0;
}

void backlight_dim(struct backlight *b, int percent)
{
	long current;

	if (!b->present || b->dimmed || !sysfs_read_long(b->brightness, &current))
		return;

	long target = b->max * percent / 100;
	/* Only an explicit 0% turns the backlight off. */
	if (target < 1 && percent > 0)
		target = 1;
	/* Already at or below the dim level (or held at 0 by second_screen_hold): keep it. */
	if (current <= target)
		target = current;
	else if (!sysfs_write_long(b->brightness, target))
		return;
	b->saved = current;
	b->target = target;
	b->dimmed = true;
}

void backlight_restore(struct backlight *b)
{
	long current;

	if (!b->dimmed)
		return;
	/* Leave it alone if something else (a hotkey, ES) set the brightness meanwhile. */
	if (!sysfs_read_long(b->brightness, &current) || current == b->target)
		sysfs_write_long(b->brightness, b->saved);
	b->dimmed = false;
}
