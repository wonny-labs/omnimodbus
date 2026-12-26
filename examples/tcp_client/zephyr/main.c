/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus TCP client on Zephyr: writes one holding register, if a value is configured, and reads some.
 * The Modbus part is in client.c; the address, port and so on are in Kconfig.
 */
#include "client.h"
#include <omnimodbus/tcp.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

int main(void)
{
	static struct omnimodbus_tcp tcp;
	static uint16_t registers[CONFIG_EXAMPLE_QUANTITY];
	const uint16_t value = (uint16_t)MAX(CONFIG_EXAMPLE_VALUE, 0);
	enum omnimodbus_result result =
		omnimodbus_tcp_client(&tcp, CONFIG_EXAMPLE_ADDRESS, CONFIG_EXAMPLE_PORT);

	if (result == OMNIMODBUS_OK) {
		result = write_and_read(&tcp.transport, CONFIG_EXAMPLE_UNIT, CONFIG_EXAMPLE_REGISTER,
					&value, CONFIG_EXAMPLE_VALUE >= 0 ? 1U : 0U, registers,
					CONFIG_EXAMPLE_QUANTITY);
	}
	if (result != OMNIMODBUS_OK) {
		printk("%s (errno %d)\n", omnimodbus_result_text(result),
		       tcp.transport.system_error);
		return 0;
	}
	for (unsigned int i = 0U; i < CONFIG_EXAMPLE_QUANTITY; i++) {
		printk("%u: %u\n", CONFIG_EXAMPLE_REGISTER + i, registers[i]);
	}
	return 0;
}
