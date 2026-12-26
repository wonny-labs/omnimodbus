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

#define UNIT OMNIMODBUS_UNIT_TCP

static void print_bits(const char *table, const uint8_t *bits, unsigned int address,
		       unsigned int count)
{
	printf("%s %u to %u:", table, address, address + count - 1U);
	for (unsigned int i = 0U; i < count; i++) {
		printf(" %d", omnimodbus_get_bit(bits, i));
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
static enum omnimodbus_result use_bits(struct omnimodbus_client *client)
{
	uint8_t bits[OMNIMODBUS_BITS_TO_BYTES(10)] = {0};
	enum omnimodbus_result result = omnimodbus_write_coil(client, UNIT, 3, true);

	/* Coils 5 to 7 become 1, 0 and 1. */
	omnimodbus_set_bit(bits, 0, true);
	omnimodbus_set_bit(bits, 2, true);
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_write_coils(client, UNIT, 5, 3, bits);
	}
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_read_coils(client, UNIT, 0, 10, bits);
	}
	if (result == OMNIMODBUS_OK) {
		print_bits("coils", bits, 0, 10);
		result = omnimodbus_read_discrete_inputs(client, UNIT, 0, 10, bits);
	}
	if (result == OMNIMODBUS_OK) {
		print_bits("discrete inputs", bits, 0, 10);
	}
	return result;
}

static enum omnimodbus_result use_registers(struct omnimodbus_client *client)
{
	const uint16_t two[2] = {1, 2};
	const uint16_t others[2] = {5, 6};
	uint16_t registers[4];
	enum omnimodbus_result result = omnimodbus_write_register(client, UNIT, 20, 1234);

	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_write_registers(client, UNIT, 21, 2, two);
	}
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_read_holding_registers(client, UNIT, 20, 3, registers);
	}
	if (result == OMNIMODBUS_OK) {
		print_registers("holding registers", registers, 20, 3);
		/* Keeps the low byte and sets the high byte to 1, in one request. */
		result = omnimodbus_mask_write_register(client, UNIT, 20, 0x00FF, 0x0100);
	}
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_read_holding_registers(client, UNIT, 20, 1, registers);
	}
	if (result == OMNIMODBUS_OK) {
		print_registers("holding registers", registers, 20, 1);
		/* Writes 30 and 31 and then reads 29 to 32, in one request. */
		result = omnimodbus_write_read_registers(client, UNIT, 30, 2, others, 29, 4,
							 registers);
	}
	if (result == OMNIMODBUS_OK) {
		print_registers("holding registers", registers, 29, 4);
		result = omnimodbus_read_input_registers(client, UNIT, 0, 4, registers);
	}
	if (result == OMNIMODBUS_OK) {
		print_registers("input registers", registers, 0, 4);
	}
	return result;
}

static void print_answer(const char *what, enum omnimodbus_result result, size_t length)
{
	if (result == OMNIMODBUS_OK) {
		printf("%s: %zu bytes\n", what, length);
	} else {
		printf("%s: %s\n", what, omnimodbus_result_text(result));
	}
}

/* Many devices do not have these two. The exception of the server is a result like any other, and the
 * connection stays open. */
static void ask_what_it_is(struct omnimodbus_client *client)
{
	/* Read device identification (43/14): the basic objects, from the first one on. */
	static const uint8_t request[] = {43, 14, 1, 0};
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t length = 0;
	enum omnimodbus_result result =
		omnimodbus_report_server_id(client, UNIT, reply, sizeof(reply), &length);

	print_answer("server ID", result, length);
	result = omnimodbus_raw_request(client, UNIT, request, sizeof(request), reply,
					sizeof(reply), &length);
	print_answer("function code 43", result, length);
}

int main(int argc, char **argv)
{
	struct omnimodbus_tcp tcp;
	struct omnimodbus_client client = {0};
	enum omnimodbus_result result;
	uint16_t port;

	if (argc != 3 || !get_number(argv[2], 1, &port)) {
		fprintf(stderr, "usage: %s host port\nWrites coils and registers of the server.\n",
			argv[0]);
		return 2;
	}
	result = omnimodbus_tcp_client(&tcp, argv[1], port);
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_client_open(&client, &tcp.transport, NULL);
	}
	if (result == OMNIMODBUS_OK) {
		result = use_bits(&client);
	}
	if (result == OMNIMODBUS_OK) {
		result = use_registers(&client);
	}
	if (result == OMNIMODBUS_OK) {
		ask_what_it_is(&client);
	} else if (result == OMNIMODBUS_ERROR_SYSTEM) {
		fprintf(stderr, "%s: %s\n", omnimodbus_result_text(result),
			strerror(tcp.transport.system_error));
	} else {
		fprintf(stderr, "%s\n", omnimodbus_result_text(result));
	}
	omnimodbus_client_close(&client);
	return result == OMNIMODBUS_OK ? 0 : 1;
}
