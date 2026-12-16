/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vkbd.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <linux/uinput.h>

static int fd = -1;

/* Punctuation on a US layout: the key, and whether it needs Shift. */
static const struct {
	char c;
	unsigned char key;
	bool shift;
} symbols[] = {
	{ ' ', KEY_SPACE, false },	{ '-', KEY_MINUS, false },     { '_', KEY_MINUS, true },
	{ '=', KEY_EQUAL, false },	{ '+', KEY_EQUAL, true },      { '[', KEY_LEFTBRACE, false },
	{ '{', KEY_LEFTBRACE, true },	{ ']', KEY_RIGHTBRACE, false }, { '}', KEY_RIGHTBRACE, true },
	{ ';', KEY_SEMICOLON, false },	{ ':', KEY_SEMICOLON, true },  { '\'', KEY_APOSTROPHE, false },
	{ '"', KEY_APOSTROPHE, true },	{ '`', KEY_GRAVE, false },     { '~', KEY_GRAVE, true },
	{ '\\', KEY_BACKSLASH, false }, { '|', KEY_BACKSLASH, true },  { ',', KEY_COMMA, false },
	{ '<', KEY_COMMA, true },	{ '.', KEY_DOT, false },       { '>', KEY_DOT, true },
	{ '/', KEY_SLASH, false },	{ '?', KEY_SLASH, true },      { '\t', KEY_TAB, false },
	{ '\n', KEY_ENTER, false },
};

/* Shifted digits, from 0 to 9. */
static const char shifted_digits[] = ")!@#$%^&*(";

static const unsigned char letter_keys[26] = {
	KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
	KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
};

static const unsigned char digit_keys[10] = {
	KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
};

static void emit(int type, int code, int value)
{
	struct input_event ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.code = code;
	ev.value = value;
	if (write(fd, &ev, sizeof(ev)) != (ssize_t)sizeof(ev))
		perror("virtual keyboard");
}

/* Each change is a frame of its own, as a real keyboard reports it. */
static void set_key(int code, int value)
{
	emit(EV_KEY, code, value);
	emit(EV_SYN, SYN_REPORT, 0);
}

bool vkbd_open(void)
{
	struct uinput_setup setup;
	int err;

	if (fd >= 0)
		return true;
	fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return false;
	memset(&setup, 0, sizeof(setup));
	setup.id.bustype = BUS_VIRTUAL;
	snprintf(setup.name, sizeof(setup.name), "Cornerstone keyboard");
	/* udev only calls a device a keyboard when it has the whole first block of
	 * keys, Esc through the letter rows; give it the main block. */
	if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0)
		goto fail;
	for (int key = KEY_ESC; key <= KEY_KPDOT; key++)
		if (ioctl(fd, UI_SET_KEYBIT, key) < 0)
			goto fail;
	if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0)
		goto fail;
	return true;
fail:
	err = errno;
	close(fd);
	fd = -1;
	errno = err;
	return false;
}

void vkbd_key(int code)
{
	if (fd < 0)
		return;
	set_key(code, 1);
	set_key(code, 0);
}

bool vkbd_type(char c)
{
	int key = -1;
	bool shift = false;
	const char *at;

	if (c >= 'a' && c <= 'z') {
		key = letter_keys[c - 'a'];
	} else if (c >= 'A' && c <= 'Z') {
		key = letter_keys[c - 'A'];
		shift = true;
	} else if (c >= '0' && c <= '9') {
		key = digit_keys[c - '0'];
	} else if (c && (at = strchr(shifted_digits, c))) {
		key = digit_keys[at - shifted_digits];
		shift = true;
	} else {
		for (size_t i = 0; i < sizeof(symbols) / sizeof(symbols[0]); i++) {
			if (symbols[i].c == c) {
				key = symbols[i].key;
				shift = symbols[i].shift;
				break;
			}
		}
	}
	if (key < 0)
		return false;
	if (fd < 0)
		return true;
	if (shift)
		set_key(KEY_LEFTSHIFT, 1);
	vkbd_key(key);
	if (shift)
		set_key(KEY_LEFTSHIFT, 0);
	return true;
}

void vkbd_close(void)
{
	if (fd < 0)
		return;
	ioctl(fd, UI_DEV_DESTROY);
	close(fd);
	fd = -1;
}
