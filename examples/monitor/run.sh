#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# htop (or top, if htop isn't installed) in a foot window that fits the bottom
# screen. Cornerstone gives the app these, from app.ini's exec:
#   BOTTOM_WIDTH, BOTTOM_HEIGHT              the bottom screen, in pixels
#   BOTTOM_NOTCH_WIDTH, BOTTOM_NOTCH_HEIGHT  what the Back button hides at the
#                                            middle of the bottom edge

COLUMNS_WANTED=${COLUMNS_WANTED:-90}

# A monospace glyph is about 0.6 times as wide as the font is tall, so this is
# the pixel size at which COLUMNS_WANTED of them span the screen. The same
# terminal then looks right on a 960 pixel panel and on a wider one.
font=$((BOTTOM_WIDTH * 10 / (COLUMNS_WANTED * 6)))

# foot pads both the top and the bottom by the same amount. Padding by the
# height of the Back button keeps the last line of text clear of it, at the
# cost of an equal empty strip at the top.
pad=0x${BOTTOM_NOTCH_HEIGHT}

if command -v htop >/dev/null; then
	tool=htop
else
	tool=top
fi

exec foot --app-id=rocknix-bottom-app \
	-o "font=monospace:pixelsize=${font}" \
	-o "pad=${pad}" \
	"$tool"
