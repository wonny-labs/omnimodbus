/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A TCP server that uses libmodbus, for the interop test; peer_main.h says how to start it. It is a
 * program of its own, so that no other program links libmodbus, and it is not installed. Written
 * from the public reference only: https://libmodbus.org/reference/
 */
#define _POSIX_C_SOURCE 200809L

#include "../peer_main.h"
#include "libmodbus_data.h"

static modbus_mapping_t *mapping;

static void serve(int connection)
{
	uint8_t request[MODBUS_TCP_MAX_ADU_LENGTH];
	/* The address is not used: the context gets a connected socket. */
	modbus_t *context = modbus_new_tcp("127.0.0.1", MODBUS_TCP_DEFAULT_PORT);
	int length;

	loopback_require(context != NULL && modbus_set_socket(context, connection) == 0,
			 "modbus_new_tcp");
	while ((length = modbus_receive(context, request)) >= 0) {
		/* 0: the request was not for this server. */
		if (length > 0 && modbus_reply(context, request, length, mapping) < 0) {
			break;
		}
	}
	modbus_free(context);
}

int main(int argc, char **argv)
{
	mapping = new_mapping();
	loopback_require(mapping != NULL, "modbus_mapping_new_start_address");
	return peer_main(argc, argv, serve);
}
