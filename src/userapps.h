/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_USERAPPS_H
#define CORNERSTONE_USERAPPS_H

#include "apps.h"

#define USERAPPS_MAX 32

/* Apps the user adds as /storage/.config/cornerstone/apps/<dir>/app.ini with
 * "name=" and "exec=" lines. Each runs as its own program in its own window,
 * which covers Cornerstone; only the Back button stays on top (see app_nav_rect()). */

/* Reads the apps directory again, sorted by name. Returns how many were found.
 * The list stays as it was while one of them is running. */
int userapps_scan(void);
const char *userapps_name(int index);
/* Picks the app that user_app.open() starts. */
void userapps_select(int index);

/* Pushed when the running app has ended by itself. */
extern Uint32 userapps_exit_event;

/* Stands in the drawer for whichever user app was selected. */
extern const struct app_def user_app;

#endif
