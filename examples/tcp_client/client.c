/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The Modbus part of the client example.
 */
#include "client.h"

enum omnimodbus_result write_and_read(struct omnimodbus_transport *transport, uint8_t unit,
				      uint16_t address, const uint16_t *write,
				      uint16_t write_quantity, uint16_t *registers,
				      uint16_t quantity)
{
	struct omnimodbus_client client = {0};
	enum omnimodbus_result result = omnimodbus_client_open(&client, transport, NULL);

	if (result == OMNIMODBUS_OK && write_quantity > 0U) {
		result = omnimodbus_write_registers(&client, unit, address, write_quantity, write);
	}
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_read_holding_registers(&client, unit, address, quantity,
							   registers);
	}
	omnimodbus_client_close(&client);
	return result;
}
