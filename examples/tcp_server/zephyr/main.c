/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus TCP server on Zephyr, with its data in four arrays. The address and port are in Kconfig.
 */
#include <omnimodbus/server.h>
#include <omnimodbus/tcp.h>
#include <zephyr/sys/printk.h>

#define CLIENTS 4U /* how many can be connected at the same time */
#define COUNT   100U

/* The data that the clients read and write. */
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

int main(void)
{
	static struct omb_server_connection connections[CLIENTS];
	static omb_pollfd entries[CLIENTS + 1U]; /* and one for listening */
	static struct omb_tcp tcp;
	static struct omb_server server;
	const struct omb_server_settings settings = {
		.callbacks = &omb_table_callbacks, /* these answer from the tables */
		.context = &tables,
		.connections = connections,
		.connection_count = CLIENTS,
	};
	enum omb_result result;

	/* So that a client sees something: each register holds ten times its address. */
	for (uint16_t i = 0U; i < COUNT; i++) {
		holding_registers[i] = (uint16_t)(10U * i);
		input_registers[i] = (uint16_t)(10U * i);
	}

	/* 1. Store the address on which the server listens. */
	result = omb_tcp_server_init(&tcp, CONFIG_EXAMPLE_ADDRESS, CONFIG_EXAMPLE_PORT, entries,
				     CLIENTS + 1U);
	/* 2. Listen. */
	if (result == OMB_OK) {
		result = omb_server_open(&server, &tcp.transport, &settings);
	}
	if (result == OMB_OK) {
		printk("listening on %s port %u\n", CONFIG_EXAMPLE_ADDRESS,
		       (unsigned int)omb_tcp_port(&tcp));
	}
	/* 3. Serve the clients. Each call returns after one second at the latest, so a program can do
	 * its own work here and use the arrays. */
	while (result == OMB_OK) {
		result = omb_server_run(&server, 1000U);
	}
	/* 4. The server has failed. */
	printk("%s (errno %d)\n", omb_result_text(result), tcp.transport.system_error);
	omb_server_close(&server);
	return 0;
}
