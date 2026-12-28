/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The requests of the master, for Linux and for Zephyr.
 */
#include "client.h"

enum omb_result write_and_read(struct omb_transport *transport, uint8_t unit,
			       uint16_t address, const uint16_t *write,
			       uint16_t write_quantity, uint16_t *registers,
			       uint16_t quantity)
{
	struct omb_client client = {0};
	enum omb_result result = omb_client_open(&client, transport, NULL);

	if (result == OMB_OK && write_quantity > 0U) {
		result = omb_write_registers(&client, unit, address, write_quantity, write);
	}
	if (result == OMB_OK) {
		result = omb_read_holding_registers(&client, unit, address, quantity,
						    registers);
	}
	omb_client_close(&client);
	return result;
}
