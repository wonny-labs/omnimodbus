/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A TCP server whose data are the variables of a program, here a simulated motor, and not arrays. The
 * server and the program share one thread and one poll() call. ../monitor reads this machine.
 *
 *   holding register 0       speed of the motor, 0 to 3000; 0 is off
 *   input registers 0 and 1  temperature as a float, high register first (ABCD)
 *   discrete input 0         1 while the motor is on
 */
#include "../arguments.h"
#include <omnimodbus.h>
#include <stdio.h>
#include <string.h>

#define CLIENTS   4U
#define SPEED_MAX 3000U
#define TICK_US   100000U

struct machine {
	uint16_t speed;
	float temperature;
};

static enum omnimodbus_result read_registers(const struct omnimodbus_access *access,
					     enum omnimodbus_table table, uint16_t address,
					     uint16_t quantity, uint16_t *registers)
{
	const struct machine *machine = access->context;
	uint16_t values[2] = {machine->speed};
	uint32_t count = 1U;

	if (table == OMNIMODBUS_INPUT_REGISTERS) {
		omnimodbus_set_float(values, machine->temperature, OMNIMODBUS_ORDER_ABCD);
		count = 2U;
	}
	if ((uint32_t)address + quantity > count) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	memcpy(registers, &values[address], quantity * sizeof(values[0]));
	return OMNIMODBUS_OK;
}

/* Checks everything before it stores anything, because a refused write must change nothing. */
static enum omnimodbus_result write_registers(const struct omnimodbus_access *access,
					      uint16_t address, uint16_t quantity,
					      const uint16_t *registers)
{
	struct machine *machine = access->context;

	if (address != 0U || quantity != 1U) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	if (registers[0] > SPEED_MAX) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	machine->speed = registers[0];
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result read_bits(const struct omnimodbus_access *access,
					enum omnimodbus_table table, uint16_t address,
					uint16_t quantity, uint8_t *bits)
{
	const struct machine *machine = access->context;

	if (table != OMNIMODBUS_DISCRETE_INPUTS) {
		return OMNIMODBUS_ILLEGAL_FUNCTION;
	}
	if (address != 0U || quantity != 1U) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	bits[0] = machine->speed > 0U;
	return OMNIMODBUS_OK;
}

static const struct omnimodbus_server_callbacks callbacks = {
	.read_bits = read_bits,
	.read_registers = read_registers,
	.write_registers = write_registers,
};

/* The work of the program: the temperature follows the speed. */
static void tick(struct machine *machine)
{
	machine->temperature +=
		(20.0f + (float)machine->speed / 50.0f - machine->temperature) / 10.0f;
}

/* Serves the clients and calls tick() ten times a second. Returns when the server fails. */
static enum omnimodbus_result run(struct omnimodbus_server *server, struct omnimodbus_tcp *tcp,
				  struct machine *machine)
{
	const struct omnimodbus_transport *transport = &tcp->transport;
	uint64_t next_tick = transport->ops->now_us(transport->context) + TICK_US;
	enum omnimodbus_result result;

	while ((result = omnimodbus_server_step(server)) == OMNIMODBUS_OK) {
		/* Entries for other descriptors of the program can follow behind these. */
		omnimodbus_pollfd entries[CLIENTS + 1U];
		size_t count = omnimodbus_tcp_poll_entries(tcp, entries, CLIENTS + 1U);
		uint64_t until = omnimodbus_server_deadline(server);
		uint64_t now = transport->ops->now_us(transport->context);

		if (now >= next_tick) {
			tick(machine);
			next_tick += TICK_US;
		}
		if (until > next_tick) {
			until = next_tick;
		}
		(void)poll(entries, (nfds_t)count,
			   until > now ? (int)((until - now) / 1000U + 1U) : 0);
	}
	return result;
}

int main(int argc, char **argv)
{
	static struct omnimodbus_server_connection connections[CLIENTS];
	static struct omnimodbus_tcp_slot slots[CLIENTS + 1U]; /* and one for listening */
	struct machine machine = {.temperature = 20.0f};
	const struct omnimodbus_server_settings settings = {
		.callbacks = &callbacks,
		.context = &machine,
		.connections = connections,
		.connection_count = CLIENTS,
	};
	struct omnimodbus_tcp tcp;
	struct omnimodbus_server server = {0};
	enum omnimodbus_result result = OMNIMODBUS_ERROR_ARGUMENT;
	uint16_t port;

	if (argc == 3 && get_number(argv[2], 0, &port)) {
		result = omnimodbus_tcp_server(&tcp, argv[1], port, slots, CLIENTS + 1U);
	}
	if (result == OMNIMODBUS_ERROR_ARGUMENT) {
		fprintf(stderr,
			"usage: %s address port\nThe address is that on which the server listens, in "
			"numbers; 127.0.0.1 is for\nclients on this computer only. With port 0, the "
			"system chooses.\n",
			argv[0]);
		return 2;
	}
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_server_open(&server, &tcp.transport, &settings);
	}
	if (result == OMNIMODBUS_OK) {
		printf("listening on %s port %u; Ctrl-C ends it\n", argv[1],
		       (unsigned int)omnimodbus_tcp_port(&tcp));
		(void)fflush(stdout);
		result = run(&server, &tcp, &machine);
	}
	fprintf(stderr, "%s: %s\n", omnimodbus_result_text(result),
		result == OMNIMODBUS_ERROR_SYSTEM ? strerror(tcp.transport.system_error) : argv[1]);
	omnimodbus_server_close(&server);
	return 1;
}
