/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Baud rates without a name, on a pseudo terminal of Linux: it keeps any rate, but has none. This
 * file is apart, because <asm/termbits.h> and <termios.h> define the same names.
 */
#define _XOPEN_SOURCE 700

#include "../src/serial_linux_baud.h"
#include "check.h"
#include <asm/ioctls.h>
#include <asm/termbits.h>
#include <errno.h>
#include <fcntl.h>
#include <omnimodbus/serial_linux.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

static void a_port_gets_a_rate_that_has_no_name(void)
{
	static const uint32_t rates[] = {14400U, 187500U, 460800U, 3000000U};
	int line = posix_openpt(O_RDWR | O_NOCTTY);
	struct omnimodbus_serial serial;
	const char *name;

	CHECK(line >= 0 && grantpt(line) == 0 && unlockpt(line) == 0);
	name = ptsname(line);
	CHECK(name != NULL);
	for (size_t i = 0U; name != NULL && i < sizeof(rates) / sizeof(rates[0]); i++) {
		const struct omnimodbus_serial_settings settings = {
			.baud = rates[i], .parity = OMNIMODBUS_PARITY_NONE};
		struct termios2 found = {0};
		enum omnimodbus_result result;

		CHECK_INT(omnimodbus_serial_linux(&serial, name, &settings), OMNIMODBUS_OK);
		result = serial.transport.ops->open(&serial);
		CHECK_INT(result, OMNIMODBUS_OK);
		if (result != OMNIMODBUS_OK) {
			break;
		}
		CHECK_INT(ioctl(serial.entry.fd, IOCTL_REQUEST(TCGETS2), &found), 0);
		CHECK_INT(found.c_ospeed, rates[i]);
		CHECK_INT(found.c_ispeed, rates[i]);
		/* The other settings stay. */
		CHECK_INT(found.c_iflag, INPCK | PARMRK);
		CHECK_INT(found.c_lflag, 0);
		CHECK((found.c_cflag & CSIZE) == CS8);
		serial.transport.ops->close(&serial, 0U);
	}
	(void)close(line);
}

static void a_file_that_is_no_port_has_no_rate(void)
{
	int file = open("/dev/null", O_RDWR);

	CHECK(file >= 0);
	CHECK_INT(omnimodbus_serial_set_baud(file, 187500U), ENOTTY);
	(void)close(file);
	CHECK_INT(omnimodbus_serial_set_baud(-1, 187500U), EBADF);
}

int main(void)
{
	RUN(a_port_gets_a_rate_that_has_no_name);
	RUN(a_file_that_is_no_port_has_no_rate);
	return check_result();
}
