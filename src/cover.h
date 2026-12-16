/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_COVER_H
#define CORNERSTONE_COVER_H

#include <stdbool.h>

#include <SDL.h>

/* Tells when another program's window lies on top of Cornerstone: the second
 * window of a dual-screen game, a game spanning both panels, lowerdeck. Windows
 * that are Cornerstone's own or that it started (the Back button, the video
 * player, user apps) don't count.
 *
 * Reads KWin's window list (org_kde_plasma_window_management) in a thread of its
 * own and pushes an SDL event of type `event` whenever that changes, with
 * user.code 1 when covered and 0 when the panel is free again.
 * Returns false where there is no such list: not under KWin, or built without
 * the protocol. Cornerstone then never counts as covered. */
bool cover_start(Uint32 event);
void cover_stop(void);

#endif
