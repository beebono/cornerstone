#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# mpv as a picture viewer on the bottom screen. mpv is a Wayland client that
# SDL's class variables don't reach, so it is given the class itself.

PHOTOS=${PHOTOS:-/storage/pictures}

# A margin as a fraction of the screen's height, so the pictures end above the
# Back button instead of running under it. One extra percent keeps them from
# touching it.
margin=$(awk -v n="$BOTTOM_NOTCH_HEIGHT" -v h="$BOTTOM_HEIGHT" 'BEGIN { printf "%.3f", n / h + 0.01 }')

exec mpv --wayland-app-id=rocknix-bottom-app \
	--fullscreen \
	--no-terminal \
	--osc=no \
	--no-input-default-bindings \
	--input-conf="$PWD/input.conf" \
	--image-display-duration=inf \
	--loop-playlist=inf \
	--video-margin-ratio-bottom="$margin" \
	"$PHOTOS"
