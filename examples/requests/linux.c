/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A TCP client that sends one request of each kind, for the server of ../tcp_server. It writes, so do
 * not run it against a real device.
 */
#include "../arguments.h"
#include <omnimodbus.h>
#include <stdio.h>
#include <string.h>

#define UNIT OMB_UNIT_TCP

static void print_bits(const char *table, const uint8_t *bits, unsigned int address,
		       unsigned int count)
{
	printf("%s %u to %u:", table, address, address + count - 1U);
	for (unsigned int i = 0U; i < count; i++) {
		printf(" %d", omb_get_bit(bits, i));
	}
	printf("\n");
}

static void print_registers(const char *table, const uint16_t *registers, unsigned int address,
			    unsigned int count)
{
	printf("%s %u to %u:", table, address, address + count - 1U);
	for (unsigned int i = 0U; i < count; i++) {
		printf(" %u", registers[i]);
	}
	printf("\n");
}

/* Coils and discrete inputs are single bits, packed eight to a byte. */
static enum omb_result use_bits(struct omb_client *client)
{
	uint8_t bits[OMB_BITS_TO_BYTES(10)] = {0};
	enum omb_result result = omb_write_coil(client, UNIT, 3, true);

	/* Coils 5 to 7 become 1, 0 and 1. */
	omb_set_bit(bits, 0, true);
	omb_set_bit(bits, 2, true);
	if (result == OMB_OK) {
		result = omb_write_coils(client, UNIT, 5, 3, bits);
	}
	if (result == OMB_OK) {
		result = omb_read_coils(client, UNIT, 0, 10, bits);
	}
	if (result == OMB_OK) {
		print_bits("coils", bits, 0, 10);
		result = omb_read_discrete_inputs(client, UNIT, 0, 10, bits);
	}
	if (result == OMB_OK) {
		print_bits("discrete inputs", bits, 0, 10);
	}
	return result;
}

static enum omb_result use_registers(struct omb_client *client)
{
	const uint16_t two[2] = {1, 2};
	const uint16_t others[2] = {5, 6};
	uint16_t registers[4];
	enum omb_result result = omb_write_register(client, UNIT, 20, 1234);

	if (result == OMB_OK) {
		result = omb_write_registers(client, UNIT, 21, 2, two);
	}
	if (result == OMB_OK) {
		result = omb_read_holding_registers(client, UNIT, 20, 3, registers);
	}
	if (result == OMB_OK) {
		print_registers("holding registers", registers, 20, 3);
		/* Keeps the low byte and sets the high byte to 1, in one request. */
		result = omb_mask_write_register(client, UNIT, 20, 0x00FF, 0x0100);
	}
	if (result == OMB_OK) {
		result = omb_read_holding_registers(client, UNIT, 20, 1, registers);
	}
	if (result == OMB_OK) {
		print_registers("holding registers", registers, 20, 1);
		/* Writes 30 and 31 and then reads 29 to 32, in one request. */
		result = omb_write_read_registers(client, UNIT, 30, 2, others, 29, 4,
						  registers);
	}
	if (result == OMB_OK) {
		print_registers("holding registers", registers, 29, 4);
		result = omb_read_input_registers(client, UNIT, 0, 4, registers);
	}
	if (result == OMB_OK) {
		print_registers("input registers", registers, 0, 4);
	}
	return result;
}

static void print_answer(const char *what, enum omb_result result, size_t length)
{
	if (result == OMB_OK) {
		printf("%s: %zu bytes\n", what, length);
	} else {
		printf("%s: %s\n", what, omb_result_text(result));
	}
}

/* Many devices do not have these two. The exception of the server is a result like any other, and the
 * connection stays open. */
static void ask_what_it_is(struct omb_client *client)
{
	/* Read device identification (43/14): the basic objects, from the first one on. */
	static const uint8_t request[] = {43, 14, 1, 0};
	uint8_t reply[OMB_PDU_MAX];
	size_t length = 0;
	enum omb_result result =
		omb_report_server_id(client, UNIT, reply, sizeof(reply), &length);

	print_answer("server ID", result, length);
	result = omb_raw_request(client, UNIT, request, sizeof(request), reply,
				 sizeof(reply), &length);
	print_answer("function code 43", result, length);
}

int main(int argc, char **argv)
{
	struct omb_tcp tcp;
	struct omb_client client = {0};
	enum omb_result result;
	uint16_t port;

	if (argc != 3 || !get_number(argv[2], 1, &port)) {
		fprintf(stderr, "usage: %s host port\nWrites coils and registers of the server.\n",
			argv[0]);
		return 2;
	}
	result = omb_tcp_client_init(&tcp, argv[1], port);
	if (result == OMB_OK) {
		result = omb_client_open(&client, &tcp.transport, NULL);
	}
	if (result == OMB_OK) {
		result = use_bits(&client);
	}
	if (result == OMB_OK) {
		result = use_registers(&client);
	}
	if (result == OMB_OK) {
		ask_what_it_is(&client);
	} else if (result == OMB_ERROR_SYSTEM) {
		fprintf(stderr, "%s: %s\n", omb_result_text(result),
			strerror(tcp.transport.system_error));
	} else {
		fprintf(stderr, "%s\n", omb_result_text(result));
	}
	omb_client_close(&client);
	return result == OMB_OK ? 0 : 1;
}
