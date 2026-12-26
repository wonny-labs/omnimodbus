/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus TCP client for the command line: writes and reads holding registers. The Modbus part is
 * in client.c; this file has the command line and opens the connection.
 */
#define _POSIX_C_SOURCE 200809L

#include "client.h"
#include <errno.h>
#include <omnimodbus/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define USAGE                                                                                      \
	"usage: %s [-p port] [-u unit] [-a address] [-n quantity] host [value...]\n"               \
	"Writes the values to the holding registers from the address on, then reads quantity\n"    \
	"registers from there. Without a value, it only reads.\n"                                  \
	"Defaults: port 502, unit 255, address 0, quantity: the number of values, or 1\n"

struct arguments {
	const char *host;
	uint16_t port;
	uint8_t unit;
	uint16_t address;
	uint16_t quantity;
	uint16_t values[OMNIMODBUS_WRITE_REGISTERS_MAX];
	uint16_t value_count;
};

/* Reads a decimal or 0x number; false when it is none, or not in the range. */
static bool get_number(const char *text, unsigned long min, unsigned long max, uint16_t *number)
{
	char *end;
	unsigned long value;

	/* strtoul() also takes a minus sign. */
	if (text[0] < '0' || text[0] > '9') {
		return false;
	}
	errno = 0;
	value = strtoul(text, &end, strncmp(text, "0x", 2) == 0 ? 16 : 10);
	if (errno != 0 || *end != '\0' || value < min || value > max) {
		return false;
	}
	*number = (uint16_t)value;
	return true;
}

static bool get_arguments(int argc, char **argv, struct arguments *arguments)
{
	uint16_t unit = OMNIMODBUS_UNIT_TCP;
	bool good = true;
	int option;

	*arguments = (struct arguments){.port = OMNIMODBUS_TCP_PORT};
	while (good && (option = getopt(argc, argv, "p:u:a:n:")) != -1) {
		if (option == 'p') {
			good = get_number(optarg, 1, UINT16_MAX, &arguments->port);
		} else if (option == 'u') {
			good = get_number(optarg, 0, UINT8_MAX, &unit);
		} else if (option == 'a') {
			good = get_number(optarg, 0, UINT16_MAX, &arguments->address);
		} else if (option == 'n') {
			good = get_number(optarg, 1, OMNIMODBUS_READ_REGISTERS_MAX,
					  &arguments->quantity);
		} else {
			good = false;
		}
	}
	if (!good || optind >= argc || argc - optind - 1 > (int)OMNIMODBUS_WRITE_REGISTERS_MAX) {
		return false;
	}
	arguments->unit = (uint8_t)unit;
	arguments->host = argv[optind++];
	while (good && optind < argc) {
		good = get_number(argv[optind++], 0, UINT16_MAX,
				  &arguments->values[arguments->value_count++]);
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
	struct omnimodbus_tcp tcp;
	enum omnimodbus_result result;

	if (!get_arguments(argc, argv, &arguments)) {
		fprintf(stderr, USAGE, argv[0]);
		return 2;
	}
	result = omnimodbus_tcp_client(&tcp, arguments.host, arguments.port);
	if (result == OMNIMODBUS_OK) {
		result = write_and_read(&tcp.transport, arguments.unit, arguments.address,
					arguments.values, arguments.value_count, registers,
					arguments.quantity);
	}
	if (result == OMNIMODBUS_ERROR_SYSTEM) {
		fprintf(stderr, "%s: %s\n", omnimodbus_result_text(result),
			strerror(tcp.transport.system_error));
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
