/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Calls one function of each part of the library, so that each part is compiled and linked.
 */
#ifdef CONFIG_MODBUS
#include <zephyr/modbus/modbus.h>
#endif

#include <omnimodbus/convert.h>
#include <omnimodbus/pdu.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/tcp_frame.h>

int main(void)
{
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
	return length > 0U ? 0 : 1;
}
