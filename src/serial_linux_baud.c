/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * termios2 of Linux, see its man page TCSETS2. It is in a file of its own, because
 * <asm/termbits.h> and <termios.h> define the same names.
 */
#include "serial_linux_baud.h"

#include <errno.h>

#ifdef __linux__
#include <asm/ioctls.h> /* TCGETS2, which <sys/ioctl.h> has with glibc only */
#include <asm/termbits.h>
#include <sys/ioctl.h>
#endif

#if defined(__linux__) && defined(TCGETS2)
int omnimodbus_serial_set_baud(int descriptor, uint32_t baud)
{
	struct termios2 settings;
	uint32_t difference;

	if (ioctl(descriptor, IOCTL_REQUEST(TCGETS2), &settings) != 0) {
		return errno;
	}
	settings.c_cflag &= ~(tcflag_t)(CBAUD | (CBAUD << IBSHIFT));
	settings.c_cflag |= (tcflag_t)(BOTHER | (BOTHER << IBSHIFT));
	settings.c_ispeed = baud;
	settings.c_ospeed = baud;
	/* The driver takes the nearest rate that it has, and this tells which. */
	if (ioctl(descriptor, IOCTL_REQUEST(TCSETS2), &settings) != 0 ||
	    ioctl(descriptor, IOCTL_REQUEST(TCGETS2), &settings) != 0) {
		return errno;
	}
	difference = settings.c_ospeed > baud ? settings.c_ospeed - baud : baud - settings.c_ospeed;
	/* More than 2 percent: the last bits of a character could be read wrongly. */
	return difference > baud / 50U ? ENOTSUP : 0;
}
#else
int omnimodbus_serial_set_baud(int descriptor, uint32_t baud)
{
	(void)descriptor;
	(void)baud;
	return ENOTSUP;
}
#endif
