/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A TCP client that reads a device once a second and goes on when the device is away for a while: time
 * limits, connecting again, what to do after an error, and a trace of the frames. The device is
 * ../own_data_server.
 */
#define _POSIX_C_SOURCE 200809L

#include "../arguments.h"
#include <omnimodbus.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static enum omb_result read_device(struct omb_client *client, float *temperature,
				   bool *motor)
{
	uint16_t registers[2];
	uint8_t bits[1];
	enum omb_result result = omb_read_input_registers(
		client, OMB_UNIT_TCP, 0, 2, registers);

	if (result == OMB_OK) {
		result = omb_read_discrete_inputs(client, OMB_UNIT_TCP, 0, 1, bits);
	}
	if (result == OMB_OK) {
		*temperature = omb_get_float(registers, OMB_ORDER_ABCD);
		*motor = omb_get_bit(bits, 0);
	}
	return result;
}

/* After these, the same request can only fail again: the program does not fit the device. */
static bool is_final(enum omb_result result)
{
	return result == OMB_ILLEGAL_FUNCTION ||
	       result == OMB_ILLEGAL_DATA_ADDRESS ||
	       result == OMB_ILLEGAL_DATA_VALUE || result == OMB_ERROR_ARGUMENT;
}

static void trace(void *context, const struct omb_trace_event *event)
{
	(void)context;
	fprintf(stderr, "%s", event->sent ? "sent    " : "received");
	for (size_t i = 0U; i < event->length; i++) {
		fprintf(stderr, " %02x", event->data[i]);
	}
	if (event->result != OMB_OK) {
		fprintf(stderr, " dropped: %s", omb_result_text(event->result));
	}
	fprintf(stderr, "\n");
}

/* Reads count times, or for ever if count is 0. */
static enum omb_result watch(struct omb_client *client,
			     const struct omb_tcp *tcp, uint16_t count)
{
	enum omb_result result = OMB_OK;

	for (unsigned int i = 0U; count == 0U || i < count; i++) {
		float temperature;
		bool motor;

		if (i > 0U) {
			(void)sleep(1U);
		}
		result = read_device(client, &temperature, &motor);
		if (result == OMB_OK) {
			printf("%.1f degrees, motor %s\n", (double)temperature, motor ? "on" : "off");
		} else if (result == OMB_ERROR_SYSTEM) {
			printf("%s: %s\n", omb_result_text(result),
			       strerror(tcp->transport.system_error));
		} else {
			printf("%s\n", omb_result_text(result));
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
	struct omb_client_settings settings = {
		.connect_ms = 2000,
		.reply_ms = 500,
		.reconnect = true, /* each request that finds the connection closed tries once */
		.retries = 1,      /* harmless here, because this program only reads */
	};
	struct omb_tcp tcp;
	struct omb_client client = {0};
	enum omb_result result;
	uint16_t port;
	uint16_t count;

	if (argc > 1 && strcmp(argv[1], "-v") == 0) {
		settings.trace = trace;
		argv++;
		argc--;
	}
	if (argc != 4 || !get_number(argv[2], 1, &port) || !get_number(argv[3], 0, &count)) {
		fprintf(stderr,
			"usage: omnimodbus_monitor [-v] host port count\nReads the example own_data_server "
			"once a second, count times; 0 means until\nit is interrupted. -v shows each "
			"frame.\n");
		return 2;
	}
	result = omb_tcp_client_init(&tcp, argv[1], port);
	if (result == OMB_OK) {
		result = omb_client_open(&client, &tcp.transport, &settings);
	}
	if (result == OMB_OK) {
		result = watch(&client, &tcp, count);
	} else if (result == OMB_ERROR_SYSTEM) {
		fprintf(stderr, "%s: %s\n", omb_result_text(result),
			strerror(tcp.transport.system_error));
	} else {
		fprintf(stderr, "%s\n", omb_result_text(result));
	}
	omb_client_close(&client);
	return result == OMB_OK ? 0 : 1;
}
