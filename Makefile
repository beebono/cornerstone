# SPDX-License-Identifier: GPL-2.0-or-later

PKG_CONFIG ?= pkg-config
PKGS := sdl2 SDL2_ttf SDL2_image

CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Wshadow -D_GNU_SOURCE
CFLAGS += $(shell $(PKG_CONFIG) --cflags $(PKGS))
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm

ifeq ($(ASAN),1)
CFLAGS += -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
LDFLAGS += -fsanitize=address,undefined
endif

SRC := $(wildcard src/*.c)
OBJ := $(SRC:.c=.o)

cornerstone: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/%.o: src/%.c $(wildcard src/*.h)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f cornerstone $(OBJ)

.PHONY: clean
