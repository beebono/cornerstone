/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_VKBD_H
#define CORNERSTONE_VKBD_H

#include <stdbool.h>

/* A keyboard device made through /dev/uinput. The compositor takes it for a real
 * one and sends its keys to the focused window, which is never Cornerstone's.
 * Keys are sent as on a US layout, the one ROCKNIX's KWin uses. */

/* Makes the device if there is none yet. Returns false with errno set when the
 * system won't allow it (no uinput, or not root). */
bool vkbd_open(void);
/* Types one ASCII character, with Shift where the US layout needs it. Returns
 * false for a character the layout has no key for. */
bool vkbd_type(char c);
/* Presses and releases one key, a KEY_* code from <linux/input-event-codes.h>. */
void vkbd_key(int code);
void vkbd_close(void);

#endif
