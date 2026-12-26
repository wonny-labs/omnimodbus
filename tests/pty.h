/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A pseudo terminal in place of a serial line: the test holds one end, and the other one has the
 * name of a device. It has no parity, and no timing: pty_line_time() makes up for that. A program
 * that the test starts gets neither descriptor. A failure of the test's own calls ends the program.
 * The including file defines _XOPEN_SOURCE as 700 first.
 */
#ifndef PTY_H_
#define PTY_H_

#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define PTY_LIMIT_MS 10000

struct pty {
	int line;   /* the end of the test */
	int device; /* keeps the other end open, so that the line exists without a program on it */
	char name[128];
};

static inline void pty_require(bool condition, const char *what)
{
	if (!condition) {
		perror(what);
		exit(2);
	}
}

static inline void pty_open(struct pty *pty)
{
	struct termios settings;
	const char *name;

	pty->line = posix_openpt(O_RDWR | O_NOCTTY);
	pty_require(pty->line >= 0, "posix_openpt");
	pty_require(grantpt(pty->line) == 0 && unlockpt(pty->line) == 0, "unlockpt");
	name = ptsname(pty->line);
	pty_require(name != NULL && strlen(name) < sizeof(pty->name), "ptsname");
	memcpy(pty->name, name, strlen(name) + 1U);
	pty->device = open(pty->name, O_RDWR | O_NOCTTY);
	pty_require(pty->device >= 0, pty->name);
	pty_require(fcntl(pty->line, F_SETFD, FD_CLOEXEC) == 0 &&
			    fcntl(pty->device, F_SETFD, FD_CLOEXEC) == 0,
		    "fcntl");
	/* Otherwise it echoes what the test sends, until a program has set it up. */
	pty_require(tcgetattr(pty->device, &settings) == 0, "tcgetattr");
	settings.c_iflag = 0;
	settings.c_oflag = 0;
	settings.c_lflag = 0;
	settings.c_cc[VMIN] = 1;
	settings.c_cc[VTIME] = 0;
	pty_require(tcsetattr(pty->device, TCSANOW, &settings) == 0, "tcsetattr");
}

static inline void pty_close(struct pty *pty)
{
	(void)close(pty->device);
	(void)close(pty->line);
}

static inline void pty_send(const struct pty *pty, const uint8_t *data, size_t length)
{
	pty_require(write(pty->line, data, length) == (ssize_t)length, "write to the line");
}

/* The baud rate that a program has set for the device; 9600 for one without a name. */
static inline unsigned long pty_baud(const struct pty *pty)
{
	struct termios settings;
	speed_t speed;

	pty_require(tcgetattr(pty->device, &settings) == 0, "tcgetattr");
	speed = cfgetospeed(&settings);
#ifdef __APPLE__
	return speed > 0 ? speed : 9600UL; /* the number itself */
#else
	switch (speed) {
	case B1200:
		return 1200UL;
	case B2400:
		return 2400UL;
	case B4800:
		return 4800UL;
	case B19200:
		return 19200UL;
	case B38400:
		return 38400UL;
	case B57600:
		return 57600UL;
	case B115200:
		return 115200UL;
	default:
		return 9600UL;
	}
#endif
}

/* Waits as long as a real line needs for so many characters of up to 12 bits. A master drops what
 * comes earlier, because no slave can answer a request that has not arrived. */
static inline void pty_line_time(const struct pty *pty, size_t length)
{
	(void)poll(NULL, 0, (int)(length * 12000UL / pty_baud(pty)) + 1);
}

/* Receives exactly length bytes. */
static inline void pty_receive(const struct pty *pty, uint8_t *data, size_t length)
{
	while (length > 0U) {
		struct pollfd entry = {.fd = pty->line, .events = POLLIN};
		ssize_t count;

		pty_require(poll(&entry, 1, PTY_LIMIT_MS) == 1, "nothing on the line");
		count = read(pty->line, data, length);
		pty_require(count > 0, "read from the line");
		data += count;
		length -= (size_t)count;
	}
}

#endif /* PTY_H_ */
