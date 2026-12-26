/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus TCP server for the command line. The Modbus part is in server.c; this file has the
 * command line and the sockets.
 */
#define _POSIX_C_SOURCE 200809L

#include "server.h"
#include <errno.h>
#include <omnimodbus/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define USAGE                                                                                      \
	"usage: %s [-p port] address\n"                                                            \
	"Serves 100 coils, discrete inputs, holding registers and input registers until it is\n"   \
	"interrupted. The address is the IPv4 or IPv6 address on which it listens: 127.0.0.1 for\n" \
	"clients on this computer only, 0.0.0.0 for all networks of this computer. Modbus has no\n" \
	"login, so everyone on these networks can then change the values.\n"                       \
	"Default: port 502, which often needs a special right. With port 0, the system chooses.\n"

/* Reads a decimal number; false when it is none, or no port. */
static bool get_port(const char *text, uint16_t *port)
{
	char *end;
	unsigned long value;

	/* strtoul() also takes a sign and spaces. */
	if (text[0] < '0' || text[0] > '9') {
		return false;
	}
	errno = 0;
	value = strtoul(text, &end, 10);
	*port = (uint16_t)value;
	return errno == 0 && *end == '\0' && value <= UINT16_MAX;
}

static bool get_arguments(int argc, char **argv, const char **address, uint16_t *port)
{
	int option;

	*port = OMNIMODBUS_TCP_PORT;
	while ((option = getopt(argc, argv, "p:")) != -1) {
		if (option != 'p' || !get_port(optarg, port)) {
			return false;
		}
	}
	*address = argv[optind];
	return argc - optind == 1;
}

int main(int argc, char **argv)
{
	static struct omnimodbus_tcp_slot slots[CLIENTS + 1U]; /* and one for listening */
	struct omnimodbus_tcp tcp;
	struct omnimodbus_server server = {0};
	enum omnimodbus_result result = OMNIMODBUS_ERROR_ARGUMENT;
	const char *address;
	uint16_t port;

	if (get_arguments(argc, argv, &address, &port)) {
		result = omnimodbus_tcp_server(&tcp, address, port, slots, CLIENTS + 1U);
	}
	if (result == OMNIMODBUS_ERROR_ARGUMENT) {
		fprintf(stderr, USAGE, argv[0]);
		return 2;
	}
	if (result == OMNIMODBUS_OK) {
		result = open_server(&server, &tcp.transport, 0U);
	}
	if (result == OMNIMODBUS_OK) {
		printf("listening on %s port %u; Ctrl-C ends it\n", address,
		       (unsigned int)omnimodbus_tcp_port(&tcp));
		(void)fflush(stdout);
	}
	while (result == OMNIMODBUS_OK) {
		result = omnimodbus_server_run(&server, 1000);
	}
	fprintf(stderr, "%s: %s\n", omnimodbus_result_text(result),
		result == OMNIMODBUS_ERROR_SYSTEM ? strerror(tcp.transport.system_error) : address);
	omnimodbus_server_close(&server);
	return 1;
}
