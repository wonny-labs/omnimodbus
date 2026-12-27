/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus RTU slave for the command line. The Modbus part is that of the TCP server example,
 * ../tcp_server/server.c; this file has the command line and sets up the port.
 */
#define _POSIX_C_SOURCE 200809L

#include "../tcp_server/server.h"
#include <errno.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/serial_linux.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define USAGE                                                                                      \
	"usage: %s [-b baud] [-P even|odd|none] [-s stop bits] [-r | -t] [-e] [-u unit] device\n"  \
	"Serves 100 coils, discrete inputs, holding registers and input registers until it is\n"   \
	"interrupted. Modbus has no login, so everyone on the line can change the values.\n"       \
	"  -r  the driver of the port switches an RS-485 transceiver with RTS; not for adapters\n" \
	"      that switch by themselves\n"                                                        \
	"  -t  the library does this, for a driver that cannot\n"                                  \
	"  -e  the line returns the sent bytes\n"                                                  \
	"Defaults: 19200 baud, even parity, 1 stop bit, unit 1\n"

/* Reads a decimal or 0x number; false when it is none, or not in the range. */
static bool get_number(const char *text, unsigned long min, unsigned long max, unsigned long *number)
{
	char *end;

	/* strtoul() also takes a minus sign. */
	if (text[0] < '0' || text[0] > '9') {
		return false;
	}
	errno = 0;
	*number = strtoul(text, &end, strncmp(text, "0x", 2) == 0 ? 16 : 10);
	return errno == 0 && *end == '\0' && *number >= min && *number <= max;
}

static bool get_parity(const char *text, enum omb_parity *parity)
{
	static const char *const names[] = {[OMB_PARITY_EVEN] = "even",
					    [OMB_PARITY_ODD] = "odd",
					    [OMB_PARITY_NONE] = "none"};

	for (unsigned int i = 0U; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strcmp(text, names[i]) == 0) {
			*parity = (enum omb_parity)i;
			return true;
		}
	}
	return false;
}

static bool get_arguments(int argc, char **argv, struct omb_serial_settings *line,
			  uint8_t *unit)
{
	unsigned long number = 0UL;
	bool good = true;
	int option;

	*line = (struct omb_serial_settings){0};
	*unit = 1U;
	while (good && (option = getopt(argc, argv, "b:P:s:rteu:")) != -1) {
		if (option == 'b') {
			good = get_number(optarg, 1, UINT32_MAX, &number);
			line->baud = (uint32_t)number;
		} else if (option == 'P') {
			good = get_parity(optarg, &line->parity);
		} else if (option == 's') {
			good = get_number(optarg, 1, 2, &number);
			line->stop_bits = (uint8_t)number;
		} else if (option == 'r') {
			line->direction = OMB_DIRECTION_DRIVER;
		} else if (option == 't') {
			line->direction = OMB_DIRECTION_LIBRARY;
		} else if (option == 'e') {
			line->local_echo = true;
		} else if (option == 'u') {
			good = get_number(optarg, 1, OMB_RTU_UNIT_MAX, &number);
			*unit = (uint8_t)number;
		} else {
			good = false;
		}
	}
	return good && argc - optind == 1;
}

int main(int argc, char **argv)
{
	struct omb_serial_settings line;
	struct omb_serial serial;
	struct omb_server server = {0};
	enum omb_result result;
	const char *device;
	uint8_t unit;

	if (!get_arguments(argc, argv, &line, &unit)) {
		fprintf(stderr, USAGE, argv[0]);
		return 2;
	}
	device = argv[optind];
	result = omb_serial_linux_init(&serial, device, &line);
	if (result == OMB_OK) {
		result = open_server(&server, &serial.transport, unit);
	}
	if (result == OMB_OK) {
		printf("unit %u on %s; Ctrl-C ends it\n", (unsigned int)unit, device);
		(void)fflush(stdout);
	}
	while (result == OMB_OK) {
		result = omb_server_run(&server, 1000);
	}
	fprintf(stderr, "%s: %s\n", omb_result_text(result),
		result == OMB_ERROR_SYSTEM ? strerror(serial.transport.system_error)
					   : device);
	omb_server_close(&server);
	return 1;
}
