/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The client calls against a server of another implementation. The server has 2000 values in each
 * table; input bit i is set when i is a multiple of 3, and input register i holds 31 * i.
 * Usage: <program> <port on 127.0.0.1>, or <program> <device> <unit> for a serial line with 115200
 * baud and no parity
 */
#include "../check.h"
#include <omnimodbus/client.h>
#include <omnimodbus/convert.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/tcp.h>
#include <stdlib.h>

#define TABLE_SIZE 2000U

static struct omnimodbus_client client;
static uint8_t unit = OMNIMODBUS_UNIT_TCP;

static void bits_come_back(void)
{
	uint8_t written[OMNIMODBUS_BITS_TO_BYTES(OMNIMODBUS_WRITE_BITS_MAX)];
	uint8_t read[OMNIMODBUS_BITS_TO_BYTES(OMNIMODBUS_READ_BITS_MAX)] = {0};

	for (size_t i = 0U; i < sizeof(written); i++) {
		written[i] = (uint8_t)(i * 7U + 1U);
	}
	CHECK_INT(omnimodbus_write_coils(&client, unit, 32, OMNIMODBUS_WRITE_BITS_MAX, written),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_coils(&client, unit, 32, OMNIMODBUS_WRITE_BITS_MAX, read),
		  OMNIMODBUS_OK);
	CHECK_BYTES(read, written, sizeof(written));

	CHECK_INT(omnimodbus_write_coil(&client, unit, 5, true), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_coils(&client, unit, 4, 3, read), OMNIMODBUS_OK);
	CHECK_INT(read[0], 0x02);
	CHECK_INT(omnimodbus_write_coil(&client, unit, 5, false), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_coils(&client, unit, 4, 3, read), OMNIMODBUS_OK);
	CHECK_INT(read[0], 0x00);
}

static void input_bits_are_read(void)
{
	uint8_t read[OMNIMODBUS_BITS_TO_BYTES(OMNIMODBUS_READ_BITS_MAX)] = {0};

	CHECK_INT(omnimodbus_read_discrete_inputs(&client, unit, 0, OMNIMODBUS_READ_BITS_MAX, read),
		  OMNIMODBUS_OK);
	for (size_t i = 0U; i < OMNIMODBUS_READ_BITS_MAX; i++) {
		CHECK_INT(omnimodbus_get_bit(read, i), i % 3U == 0U);
	}
}

static void registers_come_back(void)
{
	uint16_t written[OMNIMODBUS_WRITE_REGISTERS_MAX];
	uint16_t read[OMNIMODBUS_READ_REGISTERS_MAX] = {0};

	for (size_t i = 0U; i < OMNIMODBUS_WRITE_REGISTERS_MAX; i++) {
		written[i] = (uint16_t)(0xA000U + 257U * i);
	}
	CHECK_INT(omnimodbus_write_registers(&client, unit, 1000, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     written),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_holding_registers(&client, unit, 1000,
						    OMNIMODBUS_READ_REGISTERS_MAX, read),
		  OMNIMODBUS_OK);
	CHECK_BYTES(read, written, sizeof(written));
	CHECK_INT(read[123], 0);

	CHECK_INT(omnimodbus_write_register(&client, unit, 1999, 0x1234), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_holding_registers(&client, unit, 1999, 1, read), OMNIMODBUS_OK);
	CHECK_INT(read[0], 0x1234);

	CHECK_INT(omnimodbus_read_input_registers(&client, unit, 7, OMNIMODBUS_READ_REGISTERS_MAX,
						  read),
		  OMNIMODBUS_OK);
	for (unsigned int i = 0U; i < OMNIMODBUS_READ_REGISTERS_MAX; i++) {
		CHECK_INT(read[i], (i + 7U) * 31U);
	}
}

static void a_mask_write_changes_single_bits(void)
{
	uint16_t value = 0;

	CHECK_INT(omnimodbus_write_register(&client, unit, 40, 0x1234), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_mask_write_register(&client, unit, 40, 0xFF0F, 0x0050), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_holding_registers(&client, unit, 40, 1, &value), OMNIMODBUS_OK);
	CHECK_INT(value, 0x1254);
}

static void a_write_comes_before_the_read_of_the_same_request(void)
{
	static const uint16_t written[] = {0x0BAD, 0xCAFE};
	uint16_t read[3] = {0};

	CHECK_INT(omnimodbus_write_register(&client, unit, 60, 0x5555), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_write_read_registers(&client, unit, 61, 2, written, 60, 3, read),
		  OMNIMODBUS_OK);
	CHECK_INT(read[0], 0x5555);
	CHECK_INT(read[1], 0x0BAD);
	CHECK_INT(read[2], 0xCAFE);
}

static void the_server_reports_its_id(void)
{
	uint8_t data[OMNIMODBUS_PDU_MAX];
	size_t length = 0U;

	CHECK_INT(omnimodbus_report_server_id(&client, unit, data, sizeof(data), &length),
		  OMNIMODBUS_OK);
	/* The ID, the run indicator, and the version of the library as a text. */
	CHECK(length > 2U);
	CHECK_INT(data[1], 0xFF);
}

static void exceptions_come_through(void)
{
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	const uint8_t unknown[] = {0x41, 0x00};
	uint16_t value = 0;
	size_t length;

	CHECK_INT(omnimodbus_read_holding_registers(&client, unit, TABLE_SIZE, 1, &value),
		  OMNIMODBUS_ILLEGAL_DATA_ADDRESS);
	CHECK_INT(omnimodbus_write_register(&client, unit, TABLE_SIZE, 1),
		  OMNIMODBUS_ILLEGAL_DATA_ADDRESS);
	/* On a serial line, libmodbus 3.2.0 did not answer this code within 1 s. */
	if (unit == OMNIMODBUS_UNIT_TCP) {
		CHECK_INT(omnimodbus_raw_request(&client, unit, unknown, sizeof(unknown), reply,
						 sizeof(reply), &length),
			  OMNIMODBUS_ILLEGAL_FUNCTION);
	}
	/* The connection is still good. */
	CHECK_INT(omnimodbus_read_input_registers(&client, unit, 2, 1, &value), OMNIMODBUS_OK);
	CHECK_INT(value, 62);
}

static void a_raw_request_gets_the_whole_reply(void)
{
	static const uint8_t request[] = {0x04, 0x00, 0x03, 0x00, 0x02};
	static const uint8_t expected[] = {0x04, 0x04, 0x00, 0x5D, 0x00, 0x7C};
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t length = 0U;

	CHECK_INT(omnimodbus_raw_request(&client, unit, request, sizeof(request), reply,
					 sizeof(reply), &length),
		  OMNIMODBUS_OK);
	CHECK_INT(length, sizeof(expected));
	CHECK_BYTES(reply, expected, sizeof(expected));
}

/* The slave may start later than this program. */
static void the_slave_answers(void)
{
	enum omnimodbus_result result = OMNIMODBUS_ERROR_TIMEOUT;
	uint16_t value = 0;

	for (unsigned int i = 0U; i < 10U && result != OMNIMODBUS_OK; i++) {
		result = omnimodbus_read_input_registers(&client, unit, 3, 1, &value);
	}
	CHECK_INT(result, OMNIMODBUS_OK);
	CHECK_INT(value, 93);
}

static void a_broadcast_is_carried_out(void)
{
	static const uint16_t written[] = {0x1111, 0x2222};
	uint16_t read[2] = {0};

	CHECK_INT(omnimodbus_write_registers(&client, unit, 80, 2, (const uint16_t[2]){0}),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_write_registers(&client, OMNIMODBUS_RTU_BROADCAST, 80, 2, written),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_holding_registers(&client, unit, 80, 2, read), OMNIMODBUS_OK);
	CHECK_INT(read[0], 0x1111);
	CHECK_INT(read[1], 0x2222);
}

static void another_unit_does_not_answer(void)
{
	uint16_t value = 0;

	CHECK_INT(omnimodbus_read_holding_registers(&client, (uint8_t)(unit + 1U), 0, 1, &value),
		  OMNIMODBUS_ERROR_TIMEOUT);
	/* The line is still good. */
	CHECK_INT(omnimodbus_read_input_registers(&client, unit, 2, 1, &value), OMNIMODBUS_OK);
	CHECK_INT(value, 62);
}

int main(int argc, char **argv)
{
	const struct omnimodbus_serial_settings line = {.baud = 115200,
							.parity = OMNIMODBUS_PARITY_NONE};
	struct omnimodbus_serial serial;
	struct omnimodbus_tcp tcp;

	if (argc == 2) {
		CHECK_INT(omnimodbus_tcp_client(&tcp, "127.0.0.1",
						(uint16_t)strtoul(argv[1], NULL, 10)),
			  OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_client_open(&client, &tcp.transport, NULL), OMNIMODBUS_OK);
	} else if (argc == 3) {
		unit = (uint8_t)strtoul(argv[2], NULL, 10);
		CHECK_INT(omnimodbus_serial_linux(&serial, argv[1], &line), OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
		RUN(the_slave_answers);
		RUN(a_broadcast_is_carried_out);
		RUN(another_unit_does_not_answer);
	} else {
		return 2;
	}
	RUN(bits_come_back);
	RUN(input_bits_are_read);
	RUN(registers_come_back);
	RUN(a_mask_write_changes_single_bits);
	RUN(a_write_comes_before_the_read_of_the_same_request);
	RUN(the_server_reports_its_id);
	RUN(exceptions_come_through);
	RUN(a_raw_request_gets_the_whole_reply);
	omnimodbus_client_close(&client);
	return check_result();
}
