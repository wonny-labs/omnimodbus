/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * What the client examples cannot ask of the gateway example: bits, single writes, other function
 * codes and special units. The slave behind the gateway is the RTU slave example as unit 1.
 * Usage: <program> <port on 127.0.0.1>
 */
#include "check.h"
#include <omnimodbus.h>
#include <stdlib.h>

#define SLAVE  1U
#define SILENT 2U

static struct omb_client client;

static void coils_come_back_and_are_no_inputs(void)
{
	const uint8_t written[] = {0xA5, 0x01};
	uint8_t read[2] = {0};

	CHECK_INT(omb_write_coils(&client, SLAVE, 20, 9, written), OMB_OK);
	CHECK_INT(omb_read_coils(&client, SLAVE, 20, 9, read), OMB_OK);
	CHECK_BYTES(read, written, sizeof(written));
	CHECK_INT(omb_read_discrete_inputs(&client, SLAVE, 20, 9, read), OMB_OK);
	CHECK_INT(read[0], 0);
	CHECK_INT(read[1], 0);
}

static void single_values_are_written(void)
{
	uint8_t bits[1] = {0};
	uint16_t value = 0;

	CHECK_INT(omb_write_coil(&client, SLAVE, 40, true), OMB_OK);
	CHECK_INT(omb_read_coils(&client, SLAVE, 40, 1, bits), OMB_OK);
	CHECK_INT(bits[0], 1);
	CHECK_INT(omb_write_coil(&client, SLAVE, 40, false), OMB_OK);
	CHECK_INT(omb_read_coils(&client, SLAVE, 40, 1, bits), OMB_OK);
	CHECK_INT(bits[0], 0);
	CHECK_INT(omb_write_register(&client, SLAVE, 41, 7), OMB_OK);
	CHECK_INT(omb_read_holding_registers(&client, SLAVE, 41, 1, &value), OMB_OK);
	CHECK_INT(value, 7);
	/* The input register is another one, and still has its first value. */
	CHECK_INT(omb_read_input_registers(&client, SLAVE, 41, 1, &value), OMB_OK);
	CHECK_INT(value, 410);
}

static void codes_22_and_23_become_reads_and_writes(void)
{
	const uint16_t written = 0x1234;
	uint16_t value = 0;

	CHECK_INT(omb_write_read_registers(&client, SLAVE, 42, 1, &written, 42, 1, &value), OMB_OK);
	CHECK_INT(value, 0x1234);
	CHECK_INT(omb_mask_write_register(&client, SLAVE, 42, 0xFF0F, 0x0050), OMB_OK);
	CHECK_INT(omb_read_holding_registers(&client, SLAVE, 42, 1, &value), OMB_OK);
	CHECK_INT(value, 0x1254);
}

static void exceptions_of_the_slave_come_through(void)
{
	uint8_t bits[1] = {0};

	CHECK_INT(omb_read_coils(&client, SLAVE, 100, 1, bits), OMB_ILLEGAL_DATA_ADDRESS);
	CHECK_INT(omb_write_coils(&client, SLAVE, 99, 2, bits), OMB_ILLEGAL_DATA_ADDRESS);
	CHECK_INT(omb_write_register(&client, SLAVE, 100, 1), OMB_ILLEGAL_DATA_ADDRESS);
}

static void a_silent_unit_leaves_a_write_open(void)
{
	uint8_t bits[1] = {0};

	CHECK_INT(omb_read_discrete_inputs(&client, SILENT, 0, 1, bits), OMB_GATEWAY_TARGET_FAILED);
	CHECK_INT(omb_write_coil(&client, SILENT, 0, true), OMB_GATEWAY_TARGET_FAILED);
	CHECK_INT(omb_write_register(&client, SILENT, 0, 1), OMB_GATEWAY_TARGET_FAILED);
}

/* Unit 0 would be a broadcast on the line, which every slave carries out. */
static void other_units_do_not_reach_the_line(void)
{
	static const uint8_t units[] = {0, 248, OMB_UNIT_TCP};
	uint8_t bits[1] = {0};
	uint16_t value = 0;

	CHECK_INT(omb_write_register(&client, SLAVE, 43, 5), OMB_OK);
	for (size_t i = 0U; i < sizeof(units); i++) {
		CHECK_INT(omb_read_coils(&client, units[i], 43, 1, bits),
			  OMB_GATEWAY_PATH_UNAVAILABLE);
		CHECK_INT(omb_read_input_registers(&client, units[i], 43, 1, &value),
			  OMB_GATEWAY_PATH_UNAVAILABLE);
		CHECK_INT(omb_write_coil(&client, units[i], 43, true),
			  OMB_GATEWAY_PATH_UNAVAILABLE);
		CHECK_INT(omb_write_register(&client, units[i], 43, 6),
			  OMB_GATEWAY_PATH_UNAVAILABLE);
	}
	CHECK_INT(omb_read_coils(&client, SLAVE, 43, 1, bits), OMB_OK);
	CHECK_INT(bits[0], 0);
	CHECK_INT(omb_read_holding_registers(&client, SLAVE, 43, 1, &value), OMB_OK);
	CHECK_INT(value, 5);
}

static void other_codes_are_refused(void)
{
	uint8_t data[OMB_PDU_MAX];
	size_t length;

	CHECK_INT(omb_report_server_id(&client, SLAVE, data, sizeof(data), &length),
		  OMB_ILLEGAL_FUNCTION);
}

int main(int argc, char **argv)
{
	/* Long, so that a slow or emulated computer does not give up before the gateway answers. */
	const struct omb_client_settings settings = {.reply_ms = 5000U};
	struct omb_tcp tcp;

	if (argc != 2) {
		return 2;
	}
	CHECK_INT(omb_tcp_client_init(&tcp, "127.0.0.1", (uint16_t)strtoul(argv[1], NULL, 10)),
		  OMB_OK);
	CHECK_INT(omb_client_open(&client, &tcp.transport, &settings), OMB_OK);
	RUN(coils_come_back_and_are_no_inputs);
	RUN(single_values_are_written);
	RUN(codes_22_and_23_become_reads_and_writes);
	RUN(exceptions_of_the_slave_come_through);
	RUN(a_silent_unit_leaves_a_write_open);
	RUN(other_units_do_not_reach_the_line);
	RUN(other_codes_are_refused);
	omb_client_close(&client);
	return check_result();
}
