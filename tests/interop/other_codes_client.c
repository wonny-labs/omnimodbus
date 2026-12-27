/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * FC-7: raw requests with function codes that the library has no call for, against server.c or
 * pymodbus_peer.py. Both servers identify themselves with the same three texts.
 * Usage: <program> <port on 127.0.0.1>, or <program> <device> <unit> for a serial line with 115200
 * baud and no parity
 */
#include "../check.h"
#include <omnimodbus/client.h>
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/tcp.h>
#include <stdlib.h>

static struct omb_client client;
static uint8_t unit = OMB_UNIT_TCP;

/* The slave may start later than this program. */
static void check_exchange(const uint8_t *request, size_t request_length, const uint8_t *expected,
			   size_t expected_length)
{
	enum omb_result result = OMB_ERROR_TIMEOUT;
	uint8_t reply[OMB_PDU_MAX] = {0};
	size_t length = 0U;

	for (unsigned int i = 0U; i < 10U && result == OMB_ERROR_TIMEOUT; i++) {
		result = omb_raw_request(&client, unit, request, request_length, reply,
					 sizeof(reply), &length);
	}
	CHECK_INT(result, OMB_OK);
	CHECK_INT(length, expected_length);
	CHECK_BYTES(reply, expected, expected_length);
}

/* Code 8, sub-function 0 (APS 6.8.1). */
static void the_server_returns_the_data(void)
{
	static const uint8_t request[] = {0x08, 0x00, 0x00, 0xC3, 0x5A};

	check_exchange(request, sizeof(request), request, sizeof(request));
}

/* Code 43/14, basic identification (APS 6.21). */
static void the_server_identifies_itself(void)
{
	static const uint8_t request[] = {0x2B, 0x0E, 0x01, 0x00};
	static const uint8_t expected[] = {0x2B, 0x0E, 0x01, 0x83, 0x00, 0x00, 0x03, 0x00,
					   0x04, 'o',  'm',  'n',  'i',  0x01, 0x02, 'i',
					   'o',  0x02, 0x03, '4',  '.',  '2'};

	check_exchange(request, sizeof(request), expected, sizeof(expected));
}

int main(int argc, char **argv)
{
	const struct omb_serial_settings line = {.baud = 115200,
						 .parity = OMB_PARITY_NONE};
	struct omb_serial serial;
	struct omb_tcp tcp;

	if (argc == 2) {
		CHECK_INT(omb_tcp_client_init(&tcp, "127.0.0.1",
					      (uint16_t)strtoul(argv[1], NULL, 10)),
			  OMB_OK);
		CHECK_INT(omb_client_open(&client, &tcp.transport, NULL), OMB_OK);
	} else if (argc == 3) {
		unit = (uint8_t)strtoul(argv[2], NULL, 10);
		CHECK_INT(omb_serial_linux_init(&serial, argv[1], &line), OMB_OK);
		CHECK_INT(omb_client_open(&client, &serial.transport, NULL), OMB_OK);
	} else {
		return 2;
	}
	RUN(the_server_returns_the_data);
	RUN(the_server_identifies_itself);
	omb_client_close(&client);
	return check_result();
}
