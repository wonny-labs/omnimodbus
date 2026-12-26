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

#include <omnimodbus/client.h>
#include <omnimodbus/convert.h>
#include <omnimodbus/pdu.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/server.h>
#include <omnimodbus/tcp_frame.h>
#include <zephyr/toolchain.h>

/* QUA-6: the memory of one connection, with that of the transport. */
#define CONNECTION_MAX 1024U

#ifdef CONFIG_OMNIMODBUS_TCP
#include <omnimodbus/tcp.h>

BUILD_ASSERT(sizeof(struct omb_server_connection) + sizeof(struct omb_tcp_slot) <= CONNECTION_MAX);
BUILD_ASSERT(sizeof(struct omb_client) + sizeof(struct omb_tcp) <= CONNECTION_MAX);
#else
uint16_t omb_tcp_port(void)
{
	return 0U;
}
#endif

#ifndef CONFIG_OMNIMODBUS_CLIENT
void omb_client_close(struct omb_client *client)
{
	ARG_UNUSED(client);
}
#endif

#ifndef CONFIG_OMNIMODBUS_SERVER
void omb_server_close(struct omb_server *server)
{
	ARG_UNUSED(server);
}
#endif

int main(void)
{
	static struct omb_client client;
	static struct omb_server server;
	static uint8_t frame[OMB_TCP_FRAME_MAX];
	size_t length = omb_request_read(&frame[OMB_TCP_HEADER_LENGTH], OMB_PDU_MAX,
					 OMB_READ_HOLDING_REGISTERS, 0U, 1U);

	length = omb_tcp_frame_finish(frame, sizeof(frame), 1U, 1U, length);
	length += omb_rtu_frame_finish(frame, sizeof(frame), 1U, OMB_RTU_UNIT_MAX, 1U);
	length += omb_result_text(OMB_OK)[0] != 0 ? 1U : 0U;
	length += omb_get_bit(frame, 0U) ? 1U : 0U;
#ifdef CONFIG_MODBUS
	/* The name of no interface, so this only links the stack. */
	length += modbus_iface_get_by_name("none") < 0 ? 0U : 1U;
#endif
	omb_client_close(&client);
	omb_server_close(&server);
#ifdef CONFIG_OMNIMODBUS_TCP
	static struct omb_tcp tcp;

	length += omb_tcp_client(&tcp, "192.0.2.1", OMB_TCP_PORT) == OMB_OK ? 1U : 0U;
#else
	length += omb_tcp_port();
#endif
	return length > 0U ? 0 : 1;
}
