/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The Modbus part of the server examples, on TCP and as a slave on a serial line.
 */
#include "server.h"

#define COUNT 100U

static uint8_t coils[OMNIMODBUS_BITS_TO_BYTES(COUNT)];
static uint8_t discrete_inputs[OMNIMODBUS_BITS_TO_BYTES(COUNT)];
static uint16_t holding_registers[COUNT];
static uint16_t input_registers[COUNT];

/* For each table: the array, the address of its first member, the number of members. */
static struct omnimodbus_tables tables = {
	.coils = {coils, 0, COUNT},
	.discrete_inputs = {discrete_inputs, 0, COUNT},
	.holding_registers = {holding_registers, 0, COUNT},
	.input_registers = {input_registers, 0, COUNT},
};
static struct omnimodbus_server_connection connections[CLIENTS];

enum omnimodbus_result open_server(struct omnimodbus_server *server,
				   struct omnimodbus_transport *transport, uint8_t unit)
{
	const struct omnimodbus_server_settings settings = {
		.callbacks = &omnimodbus_table_callbacks,
		.context = &tables,
		.connections = connections,
		.connection_count = CLIENTS,
		.unit = unit,
	};

	for (uint16_t i = 0U; i < COUNT; i++) {
		holding_registers[i] = (uint16_t)(10U * i);
		input_registers[i] = (uint16_t)(10U * i);
	}
	return omnimodbus_server_open(server, transport, &settings);
}
