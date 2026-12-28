/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus TCP client for the command line: writes and reads holding registers. main() has the whole
 * use of the library; below it is only the command line.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <omnimodbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct arguments {
	const char *host;
	uint16_t port;
	uint16_t unit;
	uint16_t address;
	uint16_t quantity;
	uint16_t values[OMB_WRITE_REGISTERS_MAX];
	uint16_t value_count;
};

static bool get_arguments(int argc, char **argv, struct arguments *arguments);

int main(int argc, char **argv)
{
	struct arguments arguments;
	uint16_t registers[OMB_READ_REGISTERS_MAX];
	struct omb_tcp tcp;
	struct omb_client client = {0};
	enum omb_result result;

	if (!get_arguments(argc, argv, &arguments)) {
		return 2;
	}
	/* 1. Store the address of the device. A host name is looked up here. */
	result = omb_tcp_client_init(&tcp, arguments.host, arguments.port);

	/* 2. Start to connect. NULL stands for the default settings, such as the time limits. */
	if (result == OMB_OK) {
		result = omb_client_open(&client, &tcp.transport, NULL);
	}
	/* 3. One call for each request. It waits for the reply. */
	if (result == OMB_OK && arguments.value_count > 0U) {
		result = omb_write_registers(&client, (uint8_t)arguments.unit, arguments.address,
					     arguments.value_count, arguments.values);
	}
	if (result == OMB_OK) {
		result = omb_read_holding_registers(&client, (uint8_t)arguments.unit,
						    arguments.address, arguments.quantity,
						    registers);
	}
	/* 4. Close the connection, also after an error. */
	omb_client_close(&client);

	if (result == OMB_ERROR_SYSTEM) {
		fprintf(stderr, "%s: %s\n", omb_result_text(result),
			strerror(tcp.transport.system_error));
		return 1;
	}
	if (result != OMB_OK) {
		fprintf(stderr, "%s\n", omb_result_text(result));
		return 1;
	}
	for (unsigned int i = 0U; i < arguments.quantity; i++) {
		printf("%u: %u\n", arguments.address + i, registers[i]);
	}
	return 0;
}

/* The rest has nothing to do with Modbus. */

#define USAGE                                                                                      \
	"usage: %s [-p port] [-u unit] [-a address] [-n quantity] host [value...]\n"               \
	"Writes the values to the holding registers from the address on, then reads quantity\n"    \
	"registers from there. Without a value, it only reads.\n"                                  \
	"Defaults: port 502, unit 255, address 0, quantity: the number of values, or 1\n"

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
	*number = (uint16_t)value;
	return errno == 0 && *end == '\0' && value >= min && value <= max;
}

/* Prints the usage and returns false when the arguments are not valid. */
static bool get_arguments(int argc, char **argv, struct arguments *arguments)
{
	bool good = true;
	int option;

	*arguments = (struct arguments){.port = OMB_TCP_PORT, .unit = OMB_UNIT_TCP};
	while (good && (option = getopt(argc, argv, "p:u:a:n:")) != -1) {
		if (option == 'p') {
			good = get_number(optarg, 1, UINT16_MAX, &arguments->port);
		} else if (option == 'u') {
			good = get_number(optarg, 0, UINT8_MAX, &arguments->unit);
		} else if (option == 'a') {
			good = get_number(optarg, 0, UINT16_MAX, &arguments->address);
		} else if (option == 'n') {
			good = get_number(optarg, 1, OMB_READ_REGISTERS_MAX, &arguments->quantity);
		} else {
			good = false;
		}
	}
	good = good && optind < argc && argc - optind - 1 <= (int)OMB_WRITE_REGISTERS_MAX;
	if (good) {
		arguments->host = argv[optind++];
	}
	while (good && optind < argc) {
		good = get_number(argv[optind++], 0, UINT16_MAX,
				  &arguments->values[arguments->value_count++]);
	}
	if (arguments->quantity == 0U) {
		arguments->quantity = arguments->value_count > 0U ? arguments->value_count : 1U;
	}
	if (!good) {
		fprintf(stderr, USAGE, argv[0]);
	}
	return good;
}
