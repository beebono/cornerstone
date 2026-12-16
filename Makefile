# SPDX-License-Identifier: GPL-2.0-or-later

PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
PKGS := sdl2 SDL2_ttf SDL2_image

# KWin's window list, for noticing a dual-screen game on top of the panel
# (src/cover.c). Without the protocol file Cornerstone builds without it.
PLASMA_WM_XML ?= $(firstword $(wildcard /usr/share/plasma-wayland-protocols/plasma-window-management.xml))

CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Wshadow -D_GNU_SOURCE

SRC := $(wildcard src/*.c)
OBJ := $(SRC:.c=.o)

ifneq ($(PLASMA_WM_XML),)
PKGS += wayland-client
GEN := gen/plasma-window-management-client-protocol.h
OBJ += gen/plasma-window-management-protocol.o
CFLAGS += -DHAVE_PLASMA_WM -Igen
endif

CFLAGS += $(shell $(PKG_CONFIG) --cflags $(PKGS))
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm

ifeq ($(ASAN),1)
CFLAGS += -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
LDFLAGS += -fsanitize=address,undefined
endif

cornerstone: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/%.o: src/%.c $(wildcard src/*.h) $(GEN)
	$(CC) $(CFLAGS) -c -o $@ $<

gen/plasma-window-management-client-protocol.h: $(PLASMA_WM_XML)
	@mkdir -p gen
	$(WAYLAND_SCANNER) client-header $< $@

gen/plasma-window-management-protocol.c: $(PLASMA_WM_XML)
	@mkdir -p gen
	$(WAYLAND_SCANNER) private-code $< $@

clean:
	rm -rf cornerstone $(OBJ) src/*.o gen

.PHONY: clean
