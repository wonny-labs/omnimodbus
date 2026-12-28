/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The data and the server of the slave, for Linux and for Zephyr.
 */
#include "server.h"

#define COUNT 100U

static uint8_t coils[OMB_BITS_TO_BYTES(COUNT)];
static uint8_t discrete_inputs[OMB_BITS_TO_BYTES(COUNT)];
static uint16_t holding_registers[COUNT];
static uint16_t input_registers[COUNT];

/* For each table: the array, the address of its first member, the number of members. */
static struct omb_tables tables = {
	.coils = {coils, 0, COUNT},
	.discrete_inputs = {discrete_inputs, 0, COUNT},
	.holding_registers = {holding_registers, 0, COUNT},
	.input_registers = {input_registers, 0, COUNT},
};
static struct omb_server_connection connection; /* one, because there is one line */

enum omb_result open_server(struct omb_server *server,
			    struct omb_transport *transport, uint8_t unit)
{
	const struct omb_server_settings settings = {
		.callbacks = &omb_table_callbacks,
		.context = &tables,
		.connections = &connection,
		.connection_count = 1,
		.unit = unit,
	};

	for (uint16_t i = 0U; i < COUNT; i++) {
		holding_registers[i] = (uint16_t)(10U * i);
		input_registers[i] = (uint16_t)(10U * i);
	}
	return omb_server_open(server, transport, &settings);
}
