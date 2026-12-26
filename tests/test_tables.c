/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The ready-made tables, through omnimodbus_server_reply(). The arrays lie at the end of a heap
 * block, so that AddressSanitizer reports an access behind them; the bytes around them must not
 * change either.
 */
#include "check.h"
#include "guarded.h"
#include <omnimodbus/convert.h>
#include <omnimodbus/server.h>

#define COILS        19U
#define COILS_START  30U
#define INPUTS       9U
#define INPUTS_START 0xFFF7U /* the last one has the address 65535 */
#define HOLDING       130U
#define HOLDING_START 1000U
#define INPUT_REGISTERS 3U

static struct guarded coils_block;
static struct guarded inputs_block;
static struct guarded holding_block;
static struct guarded input_registers_block;
static struct omnimodbus_tables tables;
static uint8_t reply[OMNIMODBUS_PDU_MAX];

static void reset(void)
{
	static uint8_t before[4][GUARDED_SIZE];

	(void)guarded_copy(&coils_block, before[0], GUARDED_SIZE);
	(void)guarded_copy(&inputs_block, before[1], GUARDED_SIZE);
	(void)guarded_copy(&holding_block, before[2], GUARDED_SIZE);
	(void)guarded_copy(&input_registers_block, before[3], GUARDED_SIZE);
	tables = (struct omnimodbus_tables){
		.coils = {guarded_space(&coils_block, OMNIMODBUS_BITS_TO_BYTES(COILS)), COILS_START,
			  COILS},
		.discrete_inputs = {guarded_space(&inputs_block, OMNIMODBUS_BITS_TO_BYTES(INPUTS)),
				    INPUTS_START, INPUTS},
		.holding_registers = {(void *)guarded_space(&holding_block, 2U * HOLDING),
				      HOLDING_START, HOLDING},
		.input_registers = {(void *)guarded_space(&input_registers_block,
							  2U * INPUT_REGISTERS),
				    0U, INPUT_REGISTERS},
	};
}

/* The exception code of the reply, or 0 for a normal reply. */
static int ask(const uint8_t *request, size_t length)
{
	const struct omnimodbus_access access = {.context = &tables, .unit = 9U};
	size_t reply_length;

	memset(reply, 0xEE, sizeof(reply));
	reply_length = omnimodbus_server_reply(&omnimodbus_table_callbacks, &access, request,
					       length, reply, sizeof(reply));
	CHECK(reply_length >= 2U);
	return reply[0] == (request[0] | OMNIMODBUS_EXCEPTION_FLAG) ? reply[1] : 0;
}

#define ASK(...) ask((const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))

static int ask_read(uint8_t function, uint16_t address, uint16_t quantity)
{
	uint8_t pdu[OMNIMODBUS_PDU_MAX];
	size_t length = omnimodbus_request_read(pdu, sizeof(pdu), function, address, quantity);

	CHECK(length > 0U);
	return ask(pdu, length);
}

static int ask_write_registers(uint8_t function, uint16_t address, uint16_t quantity,
			       const uint16_t *registers)
{
	uint8_t pdu[OMNIMODBUS_PDU_MAX];
	size_t length = omnimodbus_request_write_registers(pdu, sizeof(pdu), function, address,
							   quantity, registers);

	CHECK(length > 0U);
	return ask(pdu, length);
}

static void registers_are_read_from_their_start_address(void)
{
	reset();
	tables.holding_registers.registers[0] = 0x1122U;
	tables.holding_registers.registers[HOLDING - 1U] = 0x3344U;
	tables.input_registers.registers[2] = 0x5566U;

	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, HOLDING_START, 1), 0);
	CHECK_BYTES(reply, "\x03\x02\x11\x22", 4);
	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, HOLDING_START + HOLDING - 1U, 1), 0);
	CHECK_BYTES(reply, "\x03\x02\x33\x44", 4);
	CHECK_INT(ask_read(OMNIMODBUS_READ_INPUT_REGISTERS, 0, 3), 0);
	CHECK_BYTES(reply, "\x04\x06\x00\x00\x00\x00\x55\x66", 8);
}

static void bits_are_read_from_their_start_address(void)
{
	reset();
	for (size_t i = 0U; i < COILS; i += 3U) {
		omnimodbus_set_bit(tables.coils.bits, i, true);
	}
	omnimodbus_set_bit(tables.discrete_inputs.bits, 8, true);

	CHECK_INT(ask_read(OMNIMODBUS_READ_COILS, COILS_START, COILS), 0);
	CHECK_BYTES(reply, "\x01\x03\x49\x92\x04", 5);
	/* Across the bytes of the array: the bits 6 to 16. */
	CHECK_INT(ask_read(OMNIMODBUS_READ_COILS, COILS_START + 6U, 11), 0);
	CHECK_BYTES(reply, "\x01\x02\x49\x02", 4);
	CHECK_INT(ask_read(OMNIMODBUS_READ_DISCRETE_INPUTS, 65535, 1), 0);
	CHECK_BYTES(reply, "\x02\x01\x01", 3);
	CHECK_INT(ask_read(OMNIMODBUS_READ_DISCRETE_INPUTS, INPUTS_START, INPUTS), 0);
	CHECK_BYTES(reply, "\x02\x02\x00\x01", 4);
}

static void coils_are_written_and_their_neighbours_stay(void)
{
	static const uint8_t bits[] = {0x5AU, 0x01U};
	uint8_t pdu[OMNIMODBUS_PDU_MAX];
	size_t length;

	reset();
	memset(tables.coils.bits, 0xFF, OMNIMODBUS_BITS_TO_BYTES(COILS));
	length = omnimodbus_request_write_coils(pdu, sizeof(pdu), OMNIMODBUS_WRITE_MULTIPLE_COILS,
						COILS_START + 5U, 9, bits);
	CHECK_INT(ask(pdu, length), 0);
	CHECK_BYTES(tables.coils.bits, "\x5F\xEB\xFF", 3);
	CHECK_INT(ASK(0x05, 0x00, COILS_START + 18U, 0x00, 0x00), 0);
	CHECK_BYTES(tables.coils.bits, "\x5F\xEB\xFB", 3);
	CHECK_INT(ASK(0x05, 0x00, COILS_START + 18U, 0xFF, 0x00), 0);
	CHECK_BYTES(tables.coils.bits, "\x5F\xEB\xFF", 3);
}

static void registers_are_written(void)
{
	uint16_t values[OMNIMODBUS_WRITE_REGISTERS_MAX];

	reset();
	for (uint16_t i = 0U; i < OMNIMODBUS_WRITE_REGISTERS_MAX; i++) {
		values[i] = (uint16_t)(0x0B00U + i);
	}
	CHECK_INT(ask_write_registers(OMNIMODBUS_WRITE_MULTIPLE_REGISTERS, HOLDING_START + 7U,
				      OMNIMODBUS_WRITE_REGISTERS_MAX, values),
		  0);
	CHECK_BYTES(&tables.holding_registers.registers[7], values, sizeof(values));
	CHECK_INT(tables.holding_registers.registers[6], 0);
	CHECK_INT(ask_write_registers(OMNIMODBUS_WRITE_SINGLE_REGISTER, HOLDING_START, 1, values),
		  0);
	CHECK_INT(tables.holding_registers.registers[0], 0x0B00);
	CHECK_INT(tables.holding_registers.registers[1], 0);
	/* Code 22: keep the high byte, take the low one. */
	CHECK_INT(ASK(0x16, 0x03, 0xE8, 0xFF, 0x00, 0x00, 0x77), 0);
	CHECK_INT(tables.holding_registers.registers[0], 0x0B77);
	/* Code 23: writes 2 registers, then reads 3. */
	CHECK_INT(ASK(0x17, 0x03, 0xE8, 0x00, 0x03, 0x03, 0xE9, 0x00, 0x02, 0x04, 0x01, 0x02, 0x03,
		      0x04),
		  0);
	CHECK_BYTES(reply, "\x17\x06\x0B\x77\x01\x02\x03\x04", 8);
}

static void addresses_outside_get_exception_2(void)
{
	reset();
	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, HOLDING_START - 1U, 1), 2);
	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, HOLDING_START - 1U, 2), 2);
	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, HOLDING_START + HOLDING, 1), 2);
	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, HOLDING_START + HOLDING - 1U, 2), 2);
	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, 65535, 1), 2);
	CHECK_INT(ask_read(OMNIMODBUS_READ_INPUT_REGISTERS, 3, 1), 2);
	CHECK_INT(ask_read(OMNIMODBUS_READ_COILS, COILS_START - 1U, 1), 2);
	CHECK_INT(ask_read(OMNIMODBUS_READ_COILS, COILS_START, COILS + 1U), 2);
	CHECK_INT(ask_read(OMNIMODBUS_READ_DISCRETE_INPUTS, INPUTS_START - 1U, 2), 2);
}

/* SRV-3. A copy of all arrays and of the bytes before them stays equal. */
static void a_refused_write_changes_nothing(void)
{
	static uint8_t before[2][GUARDED_SIZE];

	reset();
	for (size_t i = 0U; i < HOLDING; i++) {
		tables.holding_registers.registers[i] = (uint16_t)(0x4000U + i);
	}
	memset(tables.coils.bits, 0xA5, OMNIMODBUS_BITS_TO_BYTES(COILS));
	memcpy(before[0], coils_block.block, GUARDED_SIZE);
	memcpy(before[1], holding_block.block, GUARDED_SIZE);

	/* Codes 5 and 15: behind the last coil, and the last coil with one behind it. */
	CHECK_INT(ASK(0x05, 0x00, COILS_START + COILS, 0xFF, 0x00), 2);
	CHECK_INT(ASK(0x0F, 0x00, COILS_START + COILS - 1U, 0x00, 0x02, 0x01, 0x00), 2);
	CHECK_INT(ASK(0x0F, 0x00, COILS_START - 1U, 0x00, 0x02, 0x01, 0x00), 2);
	/* Codes 6 and 16: 0x046A is the address behind the last register. */
	CHECK_INT(ASK(0x06, 0x04, 0x6A, 0x12, 0x34), 2);
	CHECK_INT(ASK(0x10, 0x04, 0x69, 0x00, 0x02, 0x04, 0x12, 0x34, 0x56, 0x78), 2);
	CHECK_INT(ASK(0x10, 0x03, 0xE7, 0x00, 0x02, 0x04, 0x12, 0x34, 0x56, 0x78), 2);
	/* Code 22. */
	CHECK_INT(ASK(0x16, 0x04, 0x6A, 0x00, 0x00, 0x12, 0x34), 2);
	/* Code 23: a good write with a bad read, and a bad write with a good read. */
	CHECK_INT(ASK(0x17, 0x04, 0x69, 0x00, 0x02, 0x03, 0xE8, 0x00, 0x01, 0x02, 0x12, 0x34), 2);
	CHECK_INT(ASK(0x17, 0x03, 0xE8, 0x00, 0x01, 0x04, 0x69, 0x00, 0x02, 0x04, 0x12, 0x34, 0x56,
		      0x78),
		  2);
	CHECK_BYTES(coils_block.block, before[0], GUARDED_SIZE);
	CHECK_BYTES(holding_block.block, before[1], GUARDED_SIZE);
}

/* As for a function that the server does not have (APS 6, the first check of each code). */
static void a_table_that_does_not_exist_gets_exception_1(void)
{
	tables = (struct omnimodbus_tables){0};
	CHECK_INT(ask_read(OMNIMODBUS_READ_COILS, 0, 1), 1);
	CHECK_INT(ask_read(OMNIMODBUS_READ_DISCRETE_INPUTS, 0, 1), 1);
	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, 0, 1), 1);
	CHECK_INT(ask_read(OMNIMODBUS_READ_INPUT_REGISTERS, 0, 1), 1);
	CHECK_INT(ASK(0x05, 0x00, 0x00, 0xFF, 0x00), 1);
	CHECK_INT(ASK(0x06, 0x00, 0x00, 0x12, 0x34), 1);
	CHECK_INT(ASK(0x16, 0x00, 0x00, 0x00, 0x00, 0x12, 0x34), 1);
	CHECK_INT(ASK(0x11), 1);
	/* The quantity is checked first. */
	CHECK_INT(ASK(0x03, 0x00, 0x00, 0x00, 0x00), 3);
	CHECK_INT(ASK(0x01, 0x00, 0x00, 0x07, 0xD1), 3);
}

/* A table may have all 65536 addresses. */
static void the_largest_table_works(void)
{
	static uint16_t all[65536];

	tables = (struct omnimodbus_tables){.holding_registers = {all, 0U, 65536U}};
	all[65535] = 0x0A0BU;
	CHECK_INT(ask_read(OMNIMODBUS_READ_HOLDING_REGISTERS, 65535, 1), 0);
	CHECK_BYTES(reply, "\x03\x02\x0A\x0B", 4);
	CHECK_INT(ASK(0x06, 0xFF, 0xFF, 0x12, 0x34), 0);
	CHECK_INT(all[65535], 0x1234);
	CHECK_INT(all[0], 0);
}

int main(void)
{
	RUN(registers_are_read_from_their_start_address);
	RUN(bits_are_read_from_their_start_address);
	RUN(coils_are_written_and_their_neighbours_stay);
	RUN(registers_are_written);
	RUN(addresses_outside_get_exception_2);
	RUN(a_refused_write_changes_nothing);
	RUN(a_table_that_does_not_exist_gets_exception_1);
	RUN(the_largest_table_works);
	return check_result();
}
