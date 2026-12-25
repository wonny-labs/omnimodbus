/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The client calls against a server of another implementation. The server has 2000 values in each
 * table; input bit i is set when i is a multiple of 3, and input register i holds 31 * i.
 * Usage: <program> <port on 127.0.0.1>
 */
#include "../check.h"
#include <omnimodbus/client.h>
#include <omnimodbus/convert.h>
#include <omnimodbus/tcp.h>
#include <stdlib.h>

#define TABLE_SIZE 2000U

static struct omb_client client;

static void bits_come_back(void)
{
	uint8_t written[OMB_BITS_TO_BYTES(OMB_WRITE_BITS_MAX)];
	uint8_t read[OMB_BITS_TO_BYTES(OMB_READ_BITS_MAX)] = {0};

	for (size_t i = 0U; i < sizeof(written); i++) {
		written[i] = (uint8_t)(i * 7U + 1U);
	}
	CHECK_INT(omb_write_coils(&client, OMB_UNIT_TCP, 32, OMB_WRITE_BITS_MAX, written), OMB_OK);
	CHECK_INT(omb_read_coils(&client, OMB_UNIT_TCP, 32, OMB_WRITE_BITS_MAX, read), OMB_OK);
	CHECK_BYTES(read, written, sizeof(written));

	CHECK_INT(omb_write_coil(&client, OMB_UNIT_TCP, 5, true), OMB_OK);
	CHECK_INT(omb_read_coils(&client, OMB_UNIT_TCP, 4, 3, read), OMB_OK);
	CHECK_INT(read[0], 0x02);
	CHECK_INT(omb_write_coil(&client, OMB_UNIT_TCP, 5, false), OMB_OK);
	CHECK_INT(omb_read_coils(&client, OMB_UNIT_TCP, 4, 3, read), OMB_OK);
	CHECK_INT(read[0], 0x00);
}

static void input_bits_are_read(void)
{
	uint8_t read[OMB_BITS_TO_BYTES(OMB_READ_BITS_MAX)] = {0};

	CHECK_INT(omb_read_discrete_inputs(&client, OMB_UNIT_TCP, 0, OMB_READ_BITS_MAX, read),
		  OMB_OK);
	for (size_t i = 0U; i < OMB_READ_BITS_MAX; i++) {
		CHECK_INT(omb_get_bit(read, i), i % 3U == 0U);
	}
}

static void registers_come_back(void)
{
	uint16_t written[OMB_WRITE_REGISTERS_MAX];
	uint16_t read[OMB_READ_REGISTERS_MAX] = {0};

	for (size_t i = 0U; i < OMB_WRITE_REGISTERS_MAX; i++) {
		written[i] = (uint16_t)(0xA000U + 257U * i);
	}
	CHECK_INT(omb_write_registers(&client, OMB_UNIT_TCP, 1000, OMB_WRITE_REGISTERS_MAX,
				      written),
		  OMB_OK);
	CHECK_INT(omb_read_holding_registers(&client, OMB_UNIT_TCP, 1000, OMB_READ_REGISTERS_MAX,
					     read),
		  OMB_OK);
	CHECK_BYTES(read, written, sizeof(written));
	CHECK_INT(read[123], 0);

	CHECK_INT(omb_write_register(&client, OMB_UNIT_TCP, 1999, 0x1234), OMB_OK);
	CHECK_INT(omb_read_holding_registers(&client, OMB_UNIT_TCP, 1999, 1, read), OMB_OK);
	CHECK_INT(read[0], 0x1234);

	CHECK_INT(omb_read_input_registers(&client, OMB_UNIT_TCP, 7, OMB_READ_REGISTERS_MAX, read),
		  OMB_OK);
	for (unsigned int i = 0U; i < OMB_READ_REGISTERS_MAX; i++) {
		CHECK_INT(read[i], (i + 7U) * 31U);
	}
}

static void a_mask_write_changes_single_bits(void)
{
	uint16_t value = 0;

	CHECK_INT(omb_write_register(&client, OMB_UNIT_TCP, 40, 0x1234), OMB_OK);
	CHECK_INT(omb_mask_write_register(&client, OMB_UNIT_TCP, 40, 0xFF0F, 0x0050), OMB_OK);
	CHECK_INT(omb_read_holding_registers(&client, OMB_UNIT_TCP, 40, 1, &value), OMB_OK);
	CHECK_INT(value, 0x1254);
}

static void a_write_comes_before_the_read_of_the_same_request(void)
{
	static const uint16_t written[] = {0x0BAD, 0xCAFE};
	uint16_t read[3] = {0};

	CHECK_INT(omb_write_register(&client, OMB_UNIT_TCP, 60, 0x5555), OMB_OK);
	CHECK_INT(omb_write_read_registers(&client, OMB_UNIT_TCP, 61, 2, written, 60, 3, read),
		  OMB_OK);
	CHECK_INT(read[0], 0x5555);
	CHECK_INT(read[1], 0x0BAD);
	CHECK_INT(read[2], 0xCAFE);
}

static void the_server_reports_its_id(void)
{
	uint8_t data[OMB_PDU_MAX];
	size_t length = 0U;

	CHECK_INT(omb_report_server_id(&client, OMB_UNIT_TCP, data, sizeof(data), &length), OMB_OK);
	/* The ID, the run indicator, and the version of the library as a text. */
	CHECK(length > 2U);
	CHECK_INT(data[1], 0xFF);
}

static void exceptions_come_through(void)
{
	uint8_t reply[OMB_PDU_MAX];
	const uint8_t unknown[] = {0x41, 0x00};
	uint16_t value = 0;
	size_t length;

	CHECK_INT(omb_read_holding_registers(&client, OMB_UNIT_TCP, TABLE_SIZE, 1, &value),
		  OMB_ILLEGAL_DATA_ADDRESS);
	CHECK_INT(omb_write_register(&client, OMB_UNIT_TCP, TABLE_SIZE, 1),
		  OMB_ILLEGAL_DATA_ADDRESS);
	CHECK_INT(omb_raw_request(&client, OMB_UNIT_TCP, unknown, sizeof(unknown), reply,
				  sizeof(reply), &length),
		  OMB_ILLEGAL_FUNCTION);
	/* The connection is still good. */
	CHECK_INT(omb_read_input_registers(&client, OMB_UNIT_TCP, 2, 1, &value), OMB_OK);
	CHECK_INT(value, 62);
}

static void a_raw_request_gets_the_whole_reply(void)
{
	static const uint8_t request[] = {0x04, 0x00, 0x03, 0x00, 0x02};
	static const uint8_t expected[] = {0x04, 0x04, 0x00, 0x5D, 0x00, 0x7C};
	uint8_t reply[OMB_PDU_MAX];
	size_t length = 0U;

	CHECK_INT(omb_raw_request(&client, OMB_UNIT_TCP, request, sizeof(request), reply,
				  sizeof(reply), &length),
		  OMB_OK);
	CHECK_INT(length, sizeof(expected));
	CHECK_BYTES(reply, expected, sizeof(expected));
}

int main(int argc, char **argv)
{
	struct omb_tcp tcp;

	if (argc != 2) {
		return 2;
	}
	CHECK_INT(omb_tcp_client(&tcp, "127.0.0.1", (uint16_t)strtoul(argv[1], NULL, 10)), OMB_OK);
	CHECK_INT(omb_client_open(&client, &tcp.transport, NULL), OMB_OK);
	RUN(bits_come_back);
	RUN(input_bits_are_read);
	RUN(registers_come_back);
	RUN(a_mask_write_changes_single_bits);
	RUN(a_write_comes_before_the_read_of_the_same_request);
	RUN(the_server_reports_its_id);
	RUN(exceptions_come_through);
	RUN(a_raw_request_gets_the_whole_reply);
	omb_client_close(&client);
	return check_result();
}
