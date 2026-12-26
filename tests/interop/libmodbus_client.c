/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A TCP client or serial master that uses libmodbus, against server.c, which says what its tables
 * hold. It is a program of its own, so that no other program links libmodbus, and it is not
 * installed. Written from the public reference only: https://libmodbus.org/reference/
 * Usage: <program> <port on 127.0.0.1>, or <program> <device> <unit> for a serial line with 115200
 * baud and no parity
 */
#include "../check.h"
#include <errno.h>
#include <modbus.h>
#include <stdbool.h>
#include <stdlib.h>

#define TABLE_SIZE 2000

/* The largest quantities (APS 6.1, 6.3, 6.11, 6.12, 6.17). */
#define READ_BITS            2000
#define WRITE_BITS           1968
#define READ_REGISTERS       125
#define WRITE_REGISTERS      123
#define READ_WRITE_REGISTERS 121

static modbus_t *context;
static modbus_t *second; /* connected at the same time; on a serial line, the same one */
static int unit = 0xFF;

static void bits_come_back(void)
{
	uint8_t written[WRITE_BITS];
	uint8_t read[READ_BITS];

	for (int i = 0; i < WRITE_BITS; i++) {
		written[i] = (uint8_t)(i * 7 % 5 == 1);
	}
	CHECK_INT(modbus_write_bits(context, 32, WRITE_BITS, written), WRITE_BITS);
	memset(read, 0xEE, sizeof(read));
	CHECK_INT(modbus_read_bits(second, 0, READ_BITS, read), READ_BITS);
	CHECK_BYTES(&read[32], written, sizeof(written));
	for (int i = 0; i < 32; i++) {
		CHECK_INT(read[i], 0);
	}

	CHECK_INT(modbus_write_bit(context, 5, 1), 1);
	CHECK_INT(modbus_read_bits(second, 4, 3, read), 3);
	CHECK_BYTES(read, "\0\1\0", 3);
	CHECK_INT(modbus_write_bit(context, 5, 0), 1);
	CHECK_INT(modbus_read_bits(second, 4, 3, read), 3);
	CHECK_BYTES(read, "\0\0\0", 3);
}

static void inputs_are_read(void)
{
	uint8_t bits[READ_BITS];
	uint16_t registers[READ_REGISTERS];

	CHECK_INT(modbus_read_input_bits(context, 0, READ_BITS, bits), READ_BITS);
	for (int i = 0; i < READ_BITS; i++) {
		CHECK_INT(bits[i], i % 3 == 0);
	}
	CHECK_INT(modbus_read_input_registers(context, 7, READ_REGISTERS, registers),
		  READ_REGISTERS);
	for (int i = 0; i < READ_REGISTERS; i++) {
		CHECK_INT(registers[i], (i + 7) * 31);
	}
}

static void registers_come_back(void)
{
	uint16_t written[WRITE_REGISTERS];
	uint16_t read[READ_REGISTERS];

	for (int i = 0; i < WRITE_REGISTERS; i++) {
		written[i] = (uint16_t)(0xA000 + 257 * i);
	}
	CHECK_INT(modbus_write_registers(context, 1000, WRITE_REGISTERS, written),
		  WRITE_REGISTERS);
	CHECK_INT(modbus_read_registers(second, 1000, READ_REGISTERS, read), READ_REGISTERS);
	CHECK_BYTES(read, written, sizeof(written));
	CHECK_INT(read[WRITE_REGISTERS], 0);

	CHECK_INT(modbus_write_register(context, TABLE_SIZE - 1, 0x1234), 1);
	CHECK_INT(modbus_read_registers(second, TABLE_SIZE - 1, 1, read), 1);
	CHECK_INT(read[0], 0x1234);
}

static void a_mask_write_changes_single_bits(void)
{
	uint16_t value = 0;

	CHECK_INT(modbus_write_register(context, 40, 0x1234), 1);
	CHECK_INT(modbus_mask_write_register(context, 40, 0xFF0F, 0x0050), 1);
	CHECK_INT(modbus_read_registers(context, 40, 1, &value), 1);
	CHECK_INT(value, 0x1254);
}

static void a_write_comes_before_the_read_of_the_same_request(void)
{
	uint16_t written[READ_WRITE_REGISTERS];
	uint16_t read[READ_REGISTERS] = {0};

	for (int i = 0; i < READ_WRITE_REGISTERS; i++) {
		written[i] = (uint16_t)(0x0B00 + i);
	}
	CHECK_INT(modbus_write_and_read_registers(context, 302, READ_WRITE_REGISTERS, written, 300,
						  READ_REGISTERS, read),
		  READ_REGISTERS);
	CHECK_INT(read[1], 0);
	CHECK_BYTES(&read[2], written, sizeof(written));
	CHECK_INT(read[2 + READ_WRITE_REGISTERS], 0);
}

static void the_server_reports_its_id(void)
{
	uint8_t data[64];

	CHECK_INT(modbus_report_slave_id(context, sizeof(data), data), 6);
	CHECK_BYTES(data, "\x2A\xFFomni", 6);
}

static void exceptions_come_through(void)
{
	const uint8_t unknown[] = {(uint8_t)unit, 0x41, 0x00}; /* unit, function code, data */
	const uint8_t expected[] = {(uint8_t)unit, 0xC1, 0x01};
	/* Before the unit: 6 bytes of the TCP header. Behind the exception code: 2 of the CRC. */
	const bool serial = modbus_get_header_length(context) == 1;
	uint8_t reply[MODBUS_TCP_MAX_ADU_LENGTH];
	uint16_t value = 0;

	errno = 0;
	CHECK_INT(modbus_read_registers(context, TABLE_SIZE, 1, &value), -1);
	CHECK_INT(errno, EMBXILADD);
	errno = 0;
	CHECK_INT(modbus_write_register(context, TABLE_SIZE, 1), -1);
	CHECK_INT(errno, EMBXILADD);
	CHECK(modbus_send_raw_request(context, unknown, sizeof(unknown)) > 0);
	errno = 0;
	CHECK_INT(modbus_receive_confirmation(context, reply), serial ? 5 : 9);
	CHECK_BYTES(&reply[serial ? 0 : 6], expected, 3);
	/* The connection is still good. */
	CHECK_INT(modbus_read_input_registers(context, 2, 1, &value), 1);
	CHECK_INT(value, 62);
}

/* The slave may start later than this program. */
static void the_slave_answers(void)
{
	uint16_t value = 0;
	int count = -1;

	for (int i = 0; i < 10 && count != 1; i++) {
		count = modbus_read_input_registers(context, 3, 1, &value);
	}
	CHECK_INT(count, 1);
	CHECK_INT(value, 93);
}

static void a_broadcast_is_carried_out(void)
{
	uint16_t value = 0;

	CHECK_INT(modbus_write_register(context, 80, 0), 1);
	CHECK_INT(modbus_set_slave(context, MODBUS_BROADCAST_ADDRESS), 0);
	/* No slave answers it. Whether that is an error here is up to libmodbus. */
	(void)modbus_write_register(context, 80, 0x2468);
	CHECK_INT(modbus_set_slave(context, unit), 0);
	CHECK_INT(modbus_read_registers(context, 80, 1, &value), 1);
	CHECK_INT(value, 0x2468);
}

static void another_unit_does_not_answer(void)
{
	uint16_t value = 0;

	CHECK_INT(modbus_set_slave(context, unit + 1), 0);
	errno = 0;
	CHECK_INT(modbus_read_registers(context, 0, 1, &value), -1);
	CHECK_INT(errno, ETIMEDOUT);
	CHECK_INT(modbus_set_slave(context, unit), 0);
}

static modbus_t *connect_with(modbus_t *created)
{
	if (created == NULL || modbus_connect(created) != 0) {
		printf("no connection: %s\n", modbus_strerror(errno));
		exit(1);
	}
	return created;
}

int main(int argc, char **argv)
{
	if (argc == 2) {
		context = connect_with(modbus_new_tcp("127.0.0.1", atoi(argv[1])));
		second = connect_with(modbus_new_tcp("127.0.0.1", atoi(argv[1])));
	} else if (argc == 3) {
		unit = atoi(argv[2]);
		context = connect_with(modbus_new_rtu(argv[1], 115200, 'N', 8, 1));
		second = context;
		CHECK_INT(modbus_set_slave(context, unit), 0);
		RUN(the_slave_answers);
		RUN(a_broadcast_is_carried_out);
		RUN(another_unit_does_not_answer);
	} else {
		return 2;
	}
	RUN(bits_come_back);
	RUN(inputs_are_read);
	RUN(registers_come_back);
	RUN(a_mask_write_changes_single_bits);
	RUN(a_write_comes_before_the_read_of_the_same_request);
	RUN(the_server_reports_its_id);
	RUN(exceptions_come_through);
	modbus_close(context);
	modbus_free(context);
	if (second != context) {
		modbus_close(second);
		modbus_free(second);
	}
	return check_result();
}
