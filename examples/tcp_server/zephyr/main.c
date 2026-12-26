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
	static struct omb_tcp_slot slots[CLIENTS + 1U]; /* and one for listening */
	static struct omb_tcp tcp;
	static struct omb_server server;
	enum omb_result result = omb_tcp_server(&tcp, CONFIG_EXAMPLE_ADDRESS, CONFIG_EXAMPLE_PORT,
						slots, CLIENTS + 1U);

	if (result == OMB_OK) {
		result = open_server(&server, &tcp.transport, 0U);
	}
	if (result == OMB_OK) {
		printk("listening on %s port %u\n", CONFIG_EXAMPLE_ADDRESS,
		       (unsigned int)omb_tcp_port(&tcp));
	}
	while (result == OMB_OK) {
		result = omb_server_run(&server, 1000U);
	}
	printk("%s (errno %d)\n", omb_result_text(result), tcp.transport.system_error);
	omb_server_close(&server);
	return 0;
}
