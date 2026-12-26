/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server of this library for a client of another implementation. Each table has 2000 values;
 * input bit i is set when i is a multiple of 3, and input register i holds 31 * i.
 * Usage: <program> <command> [argument...]
 *   A TCP server: runs the command, in which {port} stands for the port on 127.0.0.1, serves it, and
 *   ends with its exit code.
 * Usage: <program> -d <device> <unit>
 *   A slave on a serial line with 115200 baud and no parity, until it is ended.
 */
#define _POSIX_C_SOURCE 200809L

#include "../run_command.h"
#include <omnimodbus/convert.h>
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/server.h>
#include <omnimodbus/tcp.h>
#include <stdlib.h>

#define TABLE_SIZE 2000U
#define CLIENTS    2U

static uint8_t coils[OMNIMODBUS_BITS_TO_BYTES(TABLE_SIZE)];
static uint8_t discrete_inputs[OMNIMODBUS_BITS_TO_BYTES(TABLE_SIZE)];
static uint16_t holding_registers[TABLE_SIZE];
static uint16_t input_registers[TABLE_SIZE];
static struct omnimodbus_tables tables = {
	.coils = {coils, 0U, TABLE_SIZE},
	.discrete_inputs = {discrete_inputs, 0U, TABLE_SIZE},
	.holding_registers = {holding_registers, 0U, TABLE_SIZE},
	.input_registers = {input_registers, 0U, TABLE_SIZE},
};

static size_t report_server_id(const struct omnimodbus_access *access, uint8_t *data, size_t size)
{
	static const uint8_t id[] = {0x2A, 0xFF, 'o', 'm', 'n', 'i'};

	(void)access;
	loopback_require(size >= sizeof(id), "space for the server ID");
	memcpy(data, id, sizeof(id));
	return sizeof(id);
}

/* The codes of other_codes_client.c and pymodbus_peer.py: 8 with sub-function 0, whose reply is the
 * request (APS 6.8.1), and 43/14 with the basic identification (APS 6.21). */
static size_t other_function(const struct omnimodbus_access *access, const uint8_t *request,
			     size_t request_length, uint8_t *reply, size_t reply_size)
{
	static const uint8_t echo[] = {0x08, 0x00, 0x00};
	static const uint8_t identify[] = {0x2B, 0x0E, 0x01, 0x00};
	static const uint8_t identity[] = {0x2B, 0x0E, 0x01, 0x83, 0x00, 0x00, 0x03, 0x00,
					   0x04, 'o',  'm',  'n',  'i',  0x01, 0x02, 'i',
					   'o',  0x02, 0x03, '4',  '.',  '2'};

	(void)access;
	loopback_require(reply_size >= OMNIMODBUS_PDU_MAX, "space for the reply");
	if (request_length >= sizeof(echo) && memcmp(request, echo, sizeof(echo)) == 0) {
		memcpy(reply, request, request_length);
		return request_length;
	}
	if (request_length == sizeof(identify) &&
	    memcmp(request, identify, sizeof(identify)) == 0) {
		memcpy(reply, identity, sizeof(identity));
		return sizeof(identity);
	}
	return 0U;
}

static enum omnimodbus_result serve_line(struct omnimodbus_server *server, const char *device,
					 const struct omnimodbus_server_settings *settings)
{
	const struct omnimodbus_serial_settings line = {.baud = 115200,
							.parity = OMNIMODBUS_PARITY_NONE};
	struct omnimodbus_serial serial;
	enum omnimodbus_result result = omnimodbus_serial_linux(&serial, device, &line);

	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_server_open(server, &serial.transport, settings);
	}
	while (result == OMNIMODBUS_OK) {
		result = omnimodbus_server_run(server, 1000);
	}
	omnimodbus_server_close(server);
	return result;
}

static enum omnimodbus_result serve_tcp(struct omnimodbus_server *server, char **command,
					const struct omnimodbus_server_settings *settings,
					int *status)
{
	static struct omnimodbus_tcp_slot slots[CLIENTS + 1U];
	struct omnimodbus_tcp tcp;
	enum omnimodbus_result result =
		omnimodbus_tcp_server(&tcp, "127.0.0.1", 0U, slots, CLIENTS + 1U);
	pid_t child;

	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_server_open(server, &tcp.transport, settings);
	}
	if (result == OMNIMODBUS_OK) {
		child = run_command(command, omnimodbus_tcp_port(&tcp), -1);
		while (result == OMNIMODBUS_OK && waitpid(child, status, WNOHANG) == 0) {
			result = omnimodbus_server_run(server, 20);
		}
	}
	omnimodbus_server_close(server);
	return result;
}

int main(int argc, char **argv)
{
	const bool serial = argc == 4 && strcmp(argv[1], "-d") == 0;
	static struct omnimodbus_server_connection connections[CLIENTS];
	struct omnimodbus_server_callbacks callbacks = omnimodbus_table_callbacks;
	const struct omnimodbus_server_settings settings = {
		.callbacks = &callbacks,
		.context = &tables,
		.connections = connections,
		.connection_count = CLIENTS,
		.unit = serial ? (uint8_t)strtoul(argv[3], NULL, 10) : 0U,
	};
	struct omnimodbus_server server = {0};
	enum omnimodbus_result result;
	int status = 0;

	if (argc < 2) {
		return 2;
	}
	callbacks.report_server_id = report_server_id;
	callbacks.other_function = other_function;
	for (unsigned int i = 0U; i < TABLE_SIZE; i++) {
		omnimodbus_set_bit(discrete_inputs, i, i % 3U == 0U);
		input_registers[i] = (uint16_t)(31U * i);
	}
	result = serial ? serve_line(&server, argv[2], &settings)
			: serve_tcp(&server, &argv[1], &settings, &status);
	if (result != OMNIMODBUS_OK) {
		fprintf(stderr, "%s\n", omnimodbus_result_text(result));
		return 1;
	}
	return command_result(status);
}
