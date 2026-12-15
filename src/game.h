/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CORNERSTONE_GAME_H
#define CORNERSTONE_GAME_H

#include <stdbool.h>
#include <stddef.h>

/* Finds the game ROCKNIX is running by looking for a runemu.sh process and
 * taking the ROM path from its arguments. Returns false when no game runs. */
bool game_current_rom(char *rom, size_t n);

/* ROM file name without directory or extension, for naming per-game files. */
void game_name(const char *rom, char *name, size_t n);

/* Name for per-game files: the running game's name, or "General" outside a game. */
void game_context_name(char *name, size_t n);

#endif
