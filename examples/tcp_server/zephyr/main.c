/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus TCP server on Zephyr. The Modbus part is in server.c; the address and port are in Kconfig.
 */
#include "server.h"
#include <omnimodbus/tcp.h>
#include <zephyr/sys/printk.h>

int main(void)
{
	static struct omnimodbus_tcp_slot slots[CLIENTS + 1U]; /* and one for listening */
	static struct omnimodbus_tcp tcp;
	static struct omnimodbus_server server;
	enum omnimodbus_result result = omnimodbus_tcp_server(
		&tcp, CONFIG_EXAMPLE_ADDRESS, CONFIG_EXAMPLE_PORT, slots, CLIENTS + 1U);

	if (result == OMNIMODBUS_OK) {
		result = open_server(&server, &tcp.transport, 0U);
	}
	if (result == OMNIMODBUS_OK) {
		printk("listening on %s port %u\n", CONFIG_EXAMPLE_ADDRESS,
		       (unsigned int)omnimodbus_tcp_port(&tcp));
	}
	while (result == OMNIMODBUS_OK) {
		result = omnimodbus_server_run(&server, 1000U);
	}
	printk("%s (errno %d)\n", omnimodbus_result_text(result), tcp.transport.system_error);
	omnimodbus_server_close(&server);
	return 0;
}
