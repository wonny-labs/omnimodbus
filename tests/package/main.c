/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A small program of a user: each part of the library must be there, header and code. It sends
 * nothing.
 */
#include <omnimodbus.h>

#include <stdio.h>

int main(void)
{
	static struct omb_client client;
	static struct omb_server server;
	static struct omb_tcp tcp;
	static struct omb_serial serial;

	if (omb_tcp_client_init(&tcp, NULL, OMB_TCP_PORT) != OMB_ERROR_ARGUMENT ||
	    omb_serial_linux_init(&serial, NULL, NULL) != OMB_ERROR_ARGUMENT ||
	    omb_client_open(&client, NULL, NULL) != OMB_ERROR_ARGUMENT) {
		return 1;
	}
	omb_client_close(&client);
	omb_server_close(&server);
	printf("OmniModbus %s\n", OMB_VERSION_STRING);
	return 0;
}
