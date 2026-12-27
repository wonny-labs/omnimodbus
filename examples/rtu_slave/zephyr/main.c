/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A slave of a Modbus RTU line on Zephyr. The Modbus part is in ../../tcp_server/server.c, and the line
 * in line.h.
 */
#include "line.h"
#include "server.h"
#include <zephyr/sys/printk.h>

int main(void)
{
	static struct omb_serial serial;
	static struct omb_server server;
	enum omb_result result = prepare_line(&serial);

	if (result == OMB_OK) {
		result = open_server(&server, &serial.transport, CONFIG_EXAMPLE_UNIT);
	}
	if (result == OMB_OK) {
		printk("unit %d at %d baud\n", CONFIG_EXAMPLE_UNIT, CONFIG_EXAMPLE_BAUD);
	}
	while (result == OMB_OK) {
		result = omb_server_run(&server, 1000U);
	}
	printk("%s (errno %d)\n", omb_result_text(result), serial.transport.system_error);
	omb_server_close(&server);
	return 0;
}
