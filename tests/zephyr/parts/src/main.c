/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Uses one function of each part of the library, so that each part is compiled and linked. For a part
 * that is left out, a function here has the same name: if the part were there all the same, the
 * program would not link (ROL-3).
 */
#ifdef CONFIG_MODBUS
#include <zephyr/modbus/modbus.h>
#endif

/* The one header for all. It is included before the others, so that the check below sees what it
 * brings in by itself: a part only when Kconfig has that part. */
#include <omnimodbus.h>

#if defined(CONFIG_OMNIMODBUS_CLIENT) != defined(OMNIMODBUS_CLIENT_H_) ||                          \
	defined(CONFIG_OMNIMODBUS_SERVER) != defined(OMNIMODBUS_SERVER_H_) ||                      \
	defined(CONFIG_OMNIMODBUS_TCP) != defined(OMNIMODBUS_TCP_H_) ||                            \
	defined(CONFIG_OMNIMODBUS_SERIAL) != defined(OMNIMODBUS_SERIAL_ZEPHYR_H_)
#error "omnimodbus.h does not follow Kconfig"
#endif

#include <omnimodbus/client.h>
#include <omnimodbus/convert.h>
#include <omnimodbus/pdu.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/server.h>
#include <omnimodbus/tcp_frame.h>
#include <zephyr/toolchain.h>

/* QUA-6: the memory of one TCP connection or serial line, with that of the transport. */
#define CONNECTION_MAX 1024U
#define LINE_MAX       2048U

#ifdef CONFIG_OMNIMODBUS_TCP
#include <omnimodbus/tcp.h>

BUILD_ASSERT(sizeof(struct omnimodbus_server_connection) + sizeof(struct omnimodbus_tcp_slot) <=
	     CONNECTION_MAX);
BUILD_ASSERT(sizeof(struct omnimodbus_client) + sizeof(struct omnimodbus_tcp) <= CONNECTION_MAX);
#else
uint16_t omnimodbus_tcp_port(void)
{
	return 0U;
}
#endif

#ifdef CONFIG_OMNIMODBUS_SERIAL
BUILD_ASSERT(sizeof(struct omnimodbus_server_connection) + sizeof(struct omnimodbus_serial) <=
	     LINE_MAX);
BUILD_ASSERT(sizeof(struct omnimodbus_client) + sizeof(struct omnimodbus_serial) <= LINE_MAX);
#else
void omnimodbus_serial_zephyr(void)
{
}
#endif

#ifndef CONFIG_OMNIMODBUS_CLIENT
void omnimodbus_client_close(struct omnimodbus_client *client)
{
	ARG_UNUSED(client);
}
#endif

#ifndef CONFIG_OMNIMODBUS_SERVER
void omnimodbus_server_close(struct omnimodbus_server *server)
{
	ARG_UNUSED(server);
}
#endif

int main(void)
{
	static struct omnimodbus_client client;
	static struct omnimodbus_server server;
	static uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX];
	size_t length = omnimodbus_request_read(&frame[OMNIMODBUS_TCP_HEADER_LENGTH],
						OMNIMODBUS_PDU_MAX,
						OMNIMODBUS_READ_HOLDING_REGISTERS, 0U, 1U);

	length = omnimodbus_tcp_frame_finish(frame, sizeof(frame), 1U, 1U, length);
	length +=
		omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, OMNIMODBUS_RTU_UNIT_MAX, 1U);
	length += omnimodbus_result_text(OMNIMODBUS_OK)[0] != 0 ? 1U : 0U;
	length += omnimodbus_get_bit(frame, 0U) ? 1U : 0U;
#ifdef CONFIG_MODBUS
	/* The name of no interface, so this only links the stack. */
	length += modbus_iface_get_by_name("none") < 0 ? 0U : 1U;
#endif
	omnimodbus_client_close(&client);
	omnimodbus_server_close(&server);
#ifdef CONFIG_OMNIMODBUS_TCP
	static struct omnimodbus_tcp tcp;

	length += omnimodbus_tcp_client(&tcp, "192.0.2.1", OMNIMODBUS_TCP_PORT) == OMNIMODBUS_OK
			  ? 1U
			  : 0U;
#else
	length += omnimodbus_tcp_port();
#endif
#ifdef CONFIG_OMNIMODBUS_SERIAL
	static struct omnimodbus_serial serial;

	length += omnimodbus_serial_zephyr(&serial, DEVICE_DT_GET(DT_CHOSEN(zephyr_console)), NULL) ==
				  OMNIMODBUS_OK
			  ? 1U
			  : 0U;
#else
	omnimodbus_serial_zephyr();
#endif
	return length > 0U ? 0 : 1;
}
