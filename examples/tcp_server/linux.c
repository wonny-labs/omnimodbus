/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus TCP server for the command line, with its data in four arrays. main() and what is above it
 * have the whole use of the library; below it is only the command line.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <omnimodbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CLIENTS 4U /* how many can be connected at the same time */
#define COUNT   100U

/* The data that the clients read and write. */
static uint8_t coils[OMB_BITS_TO_BYTES(COUNT)];
static uint8_t discrete_inputs[OMB_BITS_TO_BYTES(COUNT)];
static uint16_t holding_registers[COUNT];
static uint16_t input_registers[COUNT];

/* For each table: the array, the address of its first member, the number of members. */
static struct omb_tables tables = {
	.coils = {coils, 0, COUNT},
	.discrete_inputs = {discrete_inputs, 0, COUNT},
	.holding_registers = {holding_registers, 0, COUNT},
	.input_registers = {input_registers, 0, COUNT},
};

static bool get_arguments(int argc, char **argv, const char **address, uint16_t *port);
static int print_usage(const char *program);

int main(int argc, char **argv)
{
	static struct omb_server_connection connections[CLIENTS];
	static omb_pollfd entries[CLIENTS + 1U]; /* and one for listening */
	const struct omb_server_settings settings = {
		.callbacks = &omb_table_callbacks, /* these answer from the tables */
		.context = &tables,
		.connections = connections,
		.connection_count = CLIENTS,
	};
	struct omb_tcp tcp;
	struct omb_server server = {0};
	enum omb_result result;
	const char *address;
	uint16_t port;

	if (!get_arguments(argc, argv, &address, &port)) {
		return print_usage(argv[0]);
	}
	/* So that a client sees something: each register holds ten times its address. */
	for (uint16_t i = 0U; i < COUNT; i++) {
		holding_registers[i] = (uint16_t)(10U * i);
		input_registers[i] = (uint16_t)(10U * i);
	}

	/* 1. Store the address on which the server listens. */
	result = omb_tcp_server_init(&tcp, address, port, entries, CLIENTS + 1U);
	if (result == OMB_ERROR_ARGUMENT) {
		return print_usage(argv[0]);
	}
	/* 2. Listen. */
	if (result == OMB_OK) {
		result = omb_server_open(&server, &tcp.transport, &settings);
	}
	if (result == OMB_OK) {
		printf("listening on %s port %u; Ctrl-C ends it\n", address,
		       (unsigned int)omb_tcp_port(&tcp));
		(void)fflush(stdout);
	}
	/* 3. Serve the clients. Each call returns after one second at the latest, so a program can do
	 * its own work here and use the arrays. */
	while (result == OMB_OK) {
		result = omb_server_run(&server, 1000);
	}
	/* 4. The server has failed. */
	fprintf(stderr, "%s: %s\n", omb_result_text(result),
		result == OMB_ERROR_SYSTEM ? strerror(tcp.transport.system_error) : address);
	omb_server_close(&server);
	return 1;
}

/* The rest has nothing to do with Modbus. */

static int print_usage(const char *program)
{
	fprintf(stderr,
		"usage: %s [-p port] address\n"
		"Serves 100 coils, discrete inputs, holding registers and input registers until it is\n"
		"interrupted. The address is the IPv4 or IPv6 address on which it listens: 127.0.0.1 for\n"
		"clients on this computer only, 0.0.0.0 for all networks of this computer. Modbus has no\n"
		"login, so everyone on these networks can then change the values.\n"
		"Default: port 502, which often needs a special right. With port 0, the system chooses.\n",
		program);
	return 2;
}

static bool get_arguments(int argc, char **argv, const char **address, uint16_t *port)
{
	unsigned long number = OMB_TCP_PORT;
	int option;

	while ((option = getopt(argc, argv, "p:")) != -1) {
		char *end;

		/* strtoul() also takes a sign and spaces. */
		if (option != 'p' || optarg[0] < '0' || optarg[0] > '9') {
			return false;
		}
		errno = 0;
		number = strtoul(optarg, &end, 10);
		if (errno != 0 || *end != '\0' || number > UINT16_MAX) {
			return false;
		}
	}
	*port = (uint16_t)number;
	*address = argv[optind];
	return argc - optind == 1;
}
