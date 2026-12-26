/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus RTU master for the command line: writes and reads holding registers over a serial port.
 * The Modbus part is that of the TCP client example, ../tcp_client/client.c; this file has the
 * command line and sets up the port.
 */
#define _POSIX_C_SOURCE 200809L

#include "../tcp_client/client.h"
#include <errno.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/serial_linux.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define USAGE                                                                                      \
	"usage: %s [-b baud] [-P even|odd|none] [-s stop bits] [-r | -t] [-e] [-u unit]\n"       \
	"       [-a address] [-n quantity] device [value...]\n"                                    \
	"Writes the values to the holding registers from the address on, then reads quantity\n"    \
	"registers from there. Without a value, it only reads.\n"                                  \
	"  -r  the driver of the port switches an RS-485 transceiver with RTS; not for adapters\n" \
	"      that switch by themselves\n"                                                        \
	"  -t  the library does this, for a driver that cannot\n"                                  \
	"  -e  the line returns the sent bytes\n"                                                  \
	"Defaults: 19200 baud, even parity, 1 stop bit, unit 1, address 0, quantity: the number\n" \
	"of values, or 1\n"

struct arguments {
	const char *device;
	struct omnimodbus_serial_settings line;
	uint8_t unit;
	uint16_t address;
	uint16_t quantity;
	uint16_t values[OMNIMODBUS_WRITE_REGISTERS_MAX];
	uint16_t value_count;
};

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

static bool get_parity(const char *text, enum omnimodbus_parity *parity)
{
	static const char *const names[] = {[OMNIMODBUS_PARITY_EVEN] = "even",
					    [OMNIMODBUS_PARITY_ODD] = "odd",
					    [OMNIMODBUS_PARITY_NONE] = "none"};

	for (unsigned int i = 0U; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strcmp(text, names[i]) == 0) {
			*parity = (enum omnimodbus_parity)i;
			return true;
		}
	}
	return false;
}

static bool get_arguments(int argc, char **argv, struct arguments *arguments)
{
	unsigned long number = 0UL;
	bool good = true;
	int option;

	*arguments = (struct arguments){.unit = 1U};
	while (good && (option = getopt(argc, argv, "b:P:s:rteu:a:n:")) != -1) {
		if (option == 'b') {
			good = get_number(optarg, 1, UINT32_MAX, &number);
			arguments->line.baud = (uint32_t)number;
		} else if (option == 'P') {
			good = get_parity(optarg, &arguments->line.parity);
		} else if (option == 's') {
			good = get_number(optarg, 1, 2, &number);
			arguments->line.stop_bits = (uint8_t)number;
		} else if (option == 'r') {
			arguments->line.mode = OMNIMODBUS_SERIAL_RS485;
		} else if (option == 't') {
			arguments->line.mode = OMNIMODBUS_SERIAL_RTS;
		} else if (option == 'e') {
			arguments->line.local_echo = true;
		} else if (option == 'u') {
			good = get_number(optarg, 1, OMNIMODBUS_RTU_UNIT_MAX, &number);
			arguments->unit = (uint8_t)number;
		} else if (option == 'a') {
			good = get_number(optarg, 0, UINT16_MAX, &number);
			arguments->address = (uint16_t)number;
		} else if (option == 'n') {
			good = get_number(optarg, 1, OMNIMODBUS_READ_REGISTERS_MAX, &number);
			arguments->quantity = (uint16_t)number;
		} else {
			good = false;
		}
	}
	if (!good || optind >= argc || argc - optind - 1 > (int)OMNIMODBUS_WRITE_REGISTERS_MAX) {
		return false;
	}
	arguments->device = argv[optind++];
	while (good && optind < argc) {
		good = get_number(argv[optind++], 0, UINT16_MAX, &number);
		arguments->values[arguments->value_count++] = (uint16_t)number;
	}
	if (arguments->quantity == 0U) {
		arguments->quantity = arguments->value_count > 0U ? arguments->value_count : 1U;
	}
	return good;
}

int main(int argc, char **argv)
{
	struct arguments arguments;
	uint16_t registers[OMNIMODBUS_READ_REGISTERS_MAX];
	struct omnimodbus_serial serial;
	enum omnimodbus_result result;

	if (!get_arguments(argc, argv, &arguments)) {
		fprintf(stderr, USAGE, argv[0]);
		return 2;
	}
	result = omnimodbus_serial_linux(&serial, arguments.device, &arguments.line);
	if (result == OMNIMODBUS_OK) {
		result = write_and_read(&serial.transport, arguments.unit, arguments.address,
					arguments.values, arguments.value_count, registers,
					arguments.quantity);
	}
	if (result == OMNIMODBUS_ERROR_SYSTEM) {
		fprintf(stderr, "%s: %s\n", omnimodbus_result_text(result),
			strerror(serial.transport.system_error));
		return 1;
	}
	if (result != OMNIMODBUS_OK) {
		fprintf(stderr, "%s\n", omnimodbus_result_text(result));
		return 1;
	}
	for (unsigned int i = 0U; i < arguments.quantity; i++) {
		printf("%u: %u\n", arguments.address + i, registers[i]);
	}
	return 0;
}
