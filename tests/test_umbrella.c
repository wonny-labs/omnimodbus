/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * omnimodbus.h alone declares the calls of every header that this system has. It is compiled as C99,
 * and through test_umbrella.cpp as C++. No other header of the library may come before it.
 */
#include <omnimodbus.h>

#include "check.h"

#if !defined(__cplusplus) && __STDC_VERSION__ != 199901L
#error "not compiled as C99"
#endif

static void one_include_is_enough(void)
{
	static uint8_t frame[OMB_TCP_FRAME_MAX];
	static struct omb_client client;
	static struct omb_server server;
	uint16_t registers[2] = {0U, 0U};

	/* convert.h, pdu.h */
	omb_set_uint32(registers, 7U, OMB_ORDER_ABCD);
	CHECK_INT(registers[1], 7);
	CHECK_BYTES(omb_result_text(OMB_OK), "success", 8);
	/* tcp_frame.h, rtu_frame.h */
	CHECK(omb_tcp_frame_finish(frame, sizeof(frame), 1U, 1U, 1U) > 0U);
	CHECK(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 3U, 1U) > 0U);
	/* client.h, server.h, transport.h */
	CHECK_INT(omb_client_open(&client, (struct omb_transport *)NULL, NULL),
		  OMB_ERROR_ARGUMENT);
	omb_client_close(&client);
	omb_server_close(&server);
/* tcp.h, serial_linux.h */
#if defined(__unix__) || defined(__APPLE__)
	static struct omb_tcp tcp;
	static struct omb_serial serial;

	CHECK_INT(omb_tcp_client_init(&tcp, NULL, OMB_TCP_PORT),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_serial_linux_init(&serial, NULL, NULL), OMB_ERROR_ARGUMENT);
#endif
}

int main(void)
{
	RUN(one_include_is_enough);
	return check_result();
}
