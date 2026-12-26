/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * omnimodbus.h alone declares the calls of every header that this system has. It is compiled as C99,
 * and through test_umbrella.cpp as C++. No other header of the library may come before it.
 */
#include <omnimodbus.h>

#include "check.h"

static void one_include_is_enough(void)
{
	static uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX];
	static struct omnimodbus_client client;
	static struct omnimodbus_server server;
	uint16_t registers[2] = {0U, 0U};

	/* convert.h, pdu.h */
	omnimodbus_set_uint32(registers, 7U, OMNIMODBUS_ORDER_ABCD);
	CHECK_INT(registers[1], 7);
	CHECK_BYTES(omnimodbus_result_text(OMNIMODBUS_OK), "success", 8);
	/* tcp_frame.h, rtu_frame.h */
	CHECK(omnimodbus_tcp_frame_finish(frame, sizeof(frame), 1U, 1U, 1U) > 0U);
	CHECK(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, 3U, 1U) > 0U);
	/* client.h, server.h, transport.h */
	CHECK_INT(omnimodbus_client_open(&client, (struct omnimodbus_transport *)NULL, NULL),
		  OMNIMODBUS_ERROR_ARGUMENT);
	omnimodbus_client_close(&client);
	omnimodbus_server_close(&server);
/* tcp.h, serial_linux.h */
#if defined(__unix__) || defined(__APPLE__)
	static struct omnimodbus_tcp tcp;
	static struct omnimodbus_serial serial;

	CHECK_INT(omnimodbus_tcp_client(&tcp, NULL, OMNIMODBUS_TCP_PORT),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_serial_linux(&serial, NULL, NULL), OMNIMODBUS_ERROR_ARGUMENT);
#endif
}

int main(void)
{
	RUN(one_include_is_enough);
	return check_result();
}
