/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A TCP server that offers the variables of a program, here a simulated motor, with callbacks. The
 * server and the other work of the program share one loop. ../monitor reads this server.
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

/* The variables of the program. If yours are in a structure, give its address to .context of the
 * settings; the callbacks find it in access->context. */
static uint16_t speed;
static float temperature = 20.0f;

/* The work of the program, ten times a second: the temperature follows the speed. */
static void tick(void)
{
	temperature += (20.0f + (float)speed / 50.0f - temperature) / 10.0f;
}

static enum omb_result read_registers(const struct omb_access *access, enum omb_table table,
				      uint16_t address, uint16_t quantity, uint16_t *registers)
{
	uint16_t values[2] = {speed};
	uint32_t count = 1U;

	(void)access;
	if (table == OMB_INPUT_REGISTERS) {
		omb_set_float(values, temperature, OMB_ORDER_ABCD);
		count = 2U;
	}
	if ((uint32_t)address + quantity > count) {
		return OMB_ILLEGAL_DATA_ADDRESS;
	}
	memcpy(registers, &values[address], quantity * sizeof(values[0]));
	return OMB_OK;
}

/* Checks everything before it stores anything, because a refused write must change nothing. */
static enum omb_result write_registers(const struct omb_access *access, uint16_t address,
				       uint16_t quantity, const uint16_t *registers)
{
	(void)access;
	if (address != 0U || quantity != 1U) {
		return OMB_ILLEGAL_DATA_ADDRESS;
	}
	if (registers[0] > SPEED_MAX) {
		return OMB_ILLEGAL_DATA_VALUE;
	}
	speed = registers[0];
	return OMB_OK;
}

static enum omb_result read_bits(const struct omb_access *access, enum omb_table table,
				 uint16_t address, uint16_t quantity, uint8_t *bits)
{
	(void)access;
	if (table != OMB_DISCRETE_INPUTS) {
		return OMB_ILLEGAL_FUNCTION;
	}
	if (address != 0U || quantity != 1U) {
		return OMB_ILLEGAL_DATA_ADDRESS;
	}
	bits[0] = speed > 0U;
	return OMB_OK;
}

/* There is no write_coils, so a client that writes a coil gets exception 1. */
static const struct omb_server_callbacks callbacks = {
	.read_bits = read_bits,
	.read_registers = read_registers,
	.write_registers = write_registers,
};

/* The loop of the program. Returns when the server fails. */
static enum omb_result run(struct omb_server *server, struct omb_tcp *tcp)
{
	const struct omb_transport *transport = &tcp->transport;
	uint64_t next_tick = transport->ops->now_us(transport->context) + TICK_US;
	enum omb_result result;

	while ((result = omb_server_step(server)) == OMB_OK) {
		/* Entries for other descriptors of the program can follow behind these. */
		omb_pollfd entries[CLIENTS + 1U];
		size_t count = omb_tcp_poll_entries(tcp, entries, CLIENTS + 1U);
		uint64_t until = omb_server_deadline(server);

		if (transport->ops->now_us(transport->context) >= next_tick) {
			tick();
			next_tick += TICK_US;
		}
		until = until < next_tick ? until : next_tick;
		(void)poll(entries, (nfds_t)count, omb_poll_timeout(transport, until));
	}
	return result;
}

int main(int argc, char **argv)
{
	static struct omb_server_connection connections[CLIENTS];
	static omb_pollfd entries[CLIENTS + 1U]; /* and one for listening */
	const struct omb_server_settings settings = {
		.callbacks = &callbacks,
		.connections = connections,
		.connection_count = CLIENTS,
	};
	struct omb_tcp tcp;
	struct omb_server server = {0};
	enum omb_result result = OMB_ERROR_ARGUMENT;
	uint16_t port;

	if (argc == 3 && get_number(argv[2], 0, &port)) {
		result = omb_tcp_server_init(&tcp, argv[1], port, entries, CLIENTS + 1U);
	}
	if (result == OMB_ERROR_ARGUMENT) {
		fprintf(stderr,
			"usage: %s address port\nThe address is that on which the server listens, in "
			"numbers; 127.0.0.1 is for\nclients on this computer only. With port 0, the "
			"system chooses.\n",
			argv[0]);
		return 2;
	}
	if (result == OMB_OK) {
		result = omb_server_open(&server, &tcp.transport, &settings);
	}
	if (result == OMB_OK) {
		printf("listening on %s port %u; Ctrl-C ends it\n", argv[1],
		       (unsigned int)omb_tcp_port(&tcp));
		(void)fflush(stdout);
		result = run(&server, &tcp);
	}
	fprintf(stderr, "%s: %s\n", omb_result_text(result),
		result == OMB_ERROR_SYSTEM ? strerror(tcp.transport.system_error) : argv[1]);
	omb_server_close(&server);
	return 1;
}
