/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A TCP client that reads a device once a second and goes on when the device is away for a while: time
 * limits, connecting again, what to do after an error, and a trace of the frames. The device is
 * ../machine.
 */
#define _POSIX_C_SOURCE 200809L

#include "../arguments.h"
#include <omnimodbus.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static enum omnimodbus_result read_device(struct omnimodbus_client *client, float *temperature,
					  bool *motor)
{
	uint16_t registers[2];
	uint8_t bits[1];
	enum omnimodbus_result result = omnimodbus_read_input_registers(
		client, OMNIMODBUS_UNIT_TCP, 0, 2, registers);

	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_read_discrete_inputs(client, OMNIMODBUS_UNIT_TCP, 0, 1, bits);
	}
	if (result == OMNIMODBUS_OK) {
		*temperature = omnimodbus_get_float(registers, OMNIMODBUS_ORDER_ABCD);
		*motor = omnimodbus_get_bit(bits, 0);
	}
	return result;
}

/* After these, the same request can only fail again: the program does not fit the device. */
static bool is_final(enum omnimodbus_result result)
{
	return result == OMNIMODBUS_ILLEGAL_FUNCTION ||
	       result == OMNIMODBUS_ILLEGAL_DATA_ADDRESS ||
	       result == OMNIMODBUS_ILLEGAL_DATA_VALUE || result == OMNIMODBUS_ERROR_ARGUMENT;
}

static void trace(void *context, const struct omnimodbus_trace_event *event)
{
	(void)context;
	fprintf(stderr, "%s", event->sent ? "sent    " : "received");
	for (size_t i = 0U; i < event->length; i++) {
		fprintf(stderr, " %02x", event->data[i]);
	}
	if (event->result != OMNIMODBUS_OK) {
		fprintf(stderr, " dropped: %s", omnimodbus_result_text(event->result));
	}
	fprintf(stderr, "\n");
}

/* Reads count times, or for ever if count is 0. */
static enum omnimodbus_result watch(struct omnimodbus_client *client,
				    const struct omnimodbus_tcp *tcp, uint16_t count)
{
	enum omnimodbus_result result = OMNIMODBUS_OK;

	for (unsigned int i = 0U; count == 0U || i < count; i++) {
		float temperature;
		bool motor;

		if (i > 0U) {
			(void)sleep(1U);
		}
		result = read_device(client, &temperature, &motor);
		if (result == OMNIMODBUS_OK) {
			printf("%.1f degrees, motor %s\n", (double)temperature, motor ? "on" : "off");
		} else if (result == OMNIMODBUS_ERROR_SYSTEM) {
			printf("%s: %s\n", omnimodbus_result_text(result),
			       strerror(tcp->transport.system_error));
		} else {
			printf("%s\n", omnimodbus_result_text(result));
		}
		(void)fflush(stdout);
		if (is_final(result)) {
			break;
		}
	}
	return result;
}

int main(int argc, char **argv)
{
	struct omnimodbus_client_settings settings = {
		.connect_ms = 2000,
		.reply_ms = 500,
		.reconnect = true, /* each request that finds the connection closed tries once */
		.retries = 1,      /* harmless here, because this program only reads */
	};
	struct omnimodbus_tcp tcp;
	struct omnimodbus_client client = {0};
	enum omnimodbus_result result;
	uint16_t port;
	uint16_t count;

	if (argc > 1 && strcmp(argv[1], "-v") == 0) {
		settings.trace = trace;
		argv++;
		argc--;
	}
	if (argc != 4 || !get_number(argv[2], 1, &port) || !get_number(argv[3], 0, &count)) {
		fprintf(stderr,
			"usage: omnimodbus_monitor [-v] host port count\nReads the machine example "
			"once a second, count times; 0 means until it is\ninterrupted. -v shows each "
			"frame.\n");
		return 2;
	}
	result = omnimodbus_tcp_client(&tcp, argv[1], port);
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_client_open(&client, &tcp.transport, &settings);
	}
	if (result == OMNIMODBUS_OK) {
		result = watch(&client, &tcp, count);
	} else if (result == OMNIMODBUS_ERROR_SYSTEM) {
		fprintf(stderr, "%s: %s\n", omnimodbus_result_text(result),
			strerror(tcp.transport.system_error));
	} else {
		fprintf(stderr, "%s\n", omnimodbus_result_text(result));
	}
	omnimodbus_client_close(&client);
	return result == OMNIMODBUS_OK ? 0 : 1;
}
