/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus TCP client on Zephyr: writes one holding register, if a value is configured, and reads some.
 * The address, port and so on are in Kconfig.
 */
#include <omnimodbus/client.h>
#include <omnimodbus/tcp.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

int main(void)
{
	static struct omb_tcp tcp;
	static struct omb_client client;
	static uint16_t registers[CONFIG_EXAMPLE_QUANTITY];
	const uint16_t value = (uint16_t)MAX(CONFIG_EXAMPLE_VALUE, 0);

	/* 1. Store the address of the device. */
	enum omb_result result =
		omb_tcp_client_init(&tcp, CONFIG_EXAMPLE_ADDRESS, CONFIG_EXAMPLE_PORT);

	/* 2. Start to connect. NULL stands for the default settings, such as the time limits. */
	if (result == OMB_OK) {
		result = omb_client_open(&client, &tcp.transport, NULL);
	}
	/* 3. One call for each request. It waits for the reply. */
	if (result == OMB_OK && CONFIG_EXAMPLE_VALUE >= 0) {
		result = omb_write_registers(&client, CONFIG_EXAMPLE_UNIT, CONFIG_EXAMPLE_REGISTER,
					     1U, &value);
	}
	if (result == OMB_OK) {
		result = omb_read_holding_registers(&client, CONFIG_EXAMPLE_UNIT,
						    CONFIG_EXAMPLE_REGISTER,
						    CONFIG_EXAMPLE_QUANTITY, registers);
	}
	/* 4. Close the connection, also after an error. */
	omb_client_close(&client);

	if (result != OMB_OK) {
		printk("%s (errno %d)\n", omb_result_text(result),
		       tcp.transport.system_error);
		return 0;
	}
	for (unsigned int i = 0U; i < CONFIG_EXAMPLE_QUANTITY; i++) {
		printk("%u: %u\n", CONFIG_EXAMPLE_REGISTER + i, registers[i]);
	}
	return 0;
}
