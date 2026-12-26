/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The byte vectors are our own, in the formats of "MODBUS Application Protocol Specification
 * V1.1b3" (APS); each names the section that defines its format.
 */
#include "check.h"
#include "fake_server.h"
#include "guarded.h"
#include <omnimodbus/pdu.h>

static struct fake_server server;
static struct guarded request_block;
static struct guarded reply_block;
static uint8_t *reply;
static const struct omnimodbus_address peer = {4U, {192, 0, 2, 7}, 50123U, 0U};

static void reset(void)
{
	memset(&server, 0, sizeof(server));
}

static void fail_call(unsigned int call, enum omnimodbus_result result)
{
	reset();
	server.failing_call = call;
	server.failing_result = result;
}

static size_t handle_with(const struct omnimodbus_server_callbacks *callbacks,
			  const uint8_t *request, size_t length)
{
	const struct omnimodbus_access access = {.context = &server, .unit = 17U, .peer = &peer};

	reply = guarded_space(&reply_block, OMNIMODBUS_PDU_MAX);
	memset(reply, 0xEE, OMNIMODBUS_PDU_MAX);
	return omnimodbus_server_reply(callbacks, &access,
				       guarded_copy(&request_block, request, length), length, reply,
				       OMNIMODBUS_PDU_MAX);
}

static size_t handle(const uint8_t *request, size_t length)
{
	return handle_with(&fake_callbacks, request, length);
}

#define CHECK_REPLY(request, expected)                                                             \
	do {                                                                                       \
		CHECK_INT(handle((request), sizeof(request)), sizeof(expected));                   \
		CHECK_BYTES(reply, (expected), sizeof(expected));                                  \
	} while (0)

/* The exception code of the reply, 0 for a normal reply, -1 for no reply. */
static int exception_of(const uint8_t *request, size_t length)
{
	size_t reply_length = handle(request, length);

	if (reply_length == 0U) {
		return -1;
	}
	CHECK_INT(reply[0] & 0x7F, request[0] & 0x7F);
	if ((reply[0] & 0x80) == 0) {
		return 0;
	}
	CHECK_INT(reply_length, 2);
	return reply[1];
}

/* A valid request of length bytes: function, two addresses and quantities, byte count. */
static size_t make_request(uint8_t *request, uint8_t function, uint16_t address, uint16_t quantity)
{
	size_t bytes;

	memset(request, 0, 300U);
	request[0] = function;
	request[1] = (uint8_t)(address >> 8);
	request[2] = (uint8_t)address;
	request[3] = (uint8_t)(quantity >> 8);
	request[4] = (uint8_t)quantity;
	if (function <= 4U) {
		return 5U;
	}
	bytes = function == 15U ? OMNIMODBUS_BITS_TO_BYTES(quantity) : quantity * 2U;
	request[5] = (uint8_t)bytes;
	return 6U + (bytes > 255U ? 255U : bytes);
}

static size_t make_read_write(uint8_t *request, uint16_t read_address, uint16_t read_quantity,
			      uint16_t write_address, uint16_t write_quantity)
{
	size_t bytes = write_quantity * 2U;

	(void)make_request(request, 23U, read_address, read_quantity);
	request[5] = (uint8_t)(write_address >> 8);
	request[6] = (uint8_t)write_address;
	request[7] = (uint8_t)(write_quantity >> 8);
	request[8] = (uint8_t)write_quantity;
	request[9] = (uint8_t)bytes;
	return 10U + bytes;
}

static void set_bits(uint8_t *table, uint16_t address, const uint8_t *bits, size_t quantity)
{
	for (size_t i = 0U; i < quantity; i++) {
		table[address + i] = (bits[i / 8U] >> (i % 8U)) & 1U;
	}
}

static void reads_have_the_formats_of_the_specification(void)
{
	/* APS 6.1, coils 38 to 58 */
	const uint8_t read_coils[] = {0x01, 0x00, 0x25, 0x00, 0x15};
	const uint8_t coils[] = {0x01, 0x03, 0xB2, 0x4E, 0x16};
	/* APS 6.2, inputs 311 to 330 */
	const uint8_t read_inputs[] = {0x02, 0x01, 0x36, 0x00, 0x14};
	const uint8_t inputs[] = {0x02, 0x03, 0x9D, 0xE3, 0x0B};
	/* APS 6.3, registers 529 to 531 */
	const uint8_t read_holding[] = {0x03, 0x02, 0x10, 0x00, 0x03};
	const uint8_t holding[] = {0x03, 0x06, 0x91, 0xC4, 0x00, 0x00, 0x01, 0x37};
	/* APS 6.4, register 34 */
	const uint8_t read_input[] = {0x04, 0x00, 0x21, 0x00, 0x01};
	const uint8_t input[] = {0x04, 0x02, 0x8E, 0x07};

	reset();
	set_bits(server.bits[OMNIMODBUS_COILS], 37U, &coils[2], 21U);
	set_bits(server.bits[OMNIMODBUS_DISCRETE_INPUTS], 310U, &inputs[2], 20U);
	server.registers[0][528] = 0x91C4;
	server.registers[0][530] = 0x0137;
	server.registers[1][33] = 0x8E07;
	CHECK_REPLY(read_coils, coils);
	CHECK_REPLY(read_inputs, inputs);
	CHECK_REPLY(read_holding, holding);
	CHECK_REPLY(read_input, input);
	CHECK_INT(server.writes, 0);
}

static void writes_have_the_formats_of_the_specification(void)
{
	/* APS 6.5, coil 214 on */
	const uint8_t write_coil[] = {0x05, 0x00, 0xD5, 0xFF, 0x00};
	/* APS 6.6, register 42 */
	const uint8_t write_register[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	/* APS 6.11, eleven coils from coil 72 */
	const uint8_t write_coils[] = {0x0F, 0x00, 0x47, 0x00, 0x0B, 0x02, 0xE6, 0x05};
	const uint8_t coils_written[] = {0x0F, 0x00, 0x47, 0x00, 0x0B};
	const uint8_t states[] = {0, 0, 1, 1, 0, 0, 1, 1, 1, 1, 0, 1, 0};
	/* APS 6.12, two registers from register 42 */
	const uint8_t write_registers[] = {0x10, 0x00, 0x29, 0x00, 0x02,
					   0x04, 0x00, 0xC3, 0x80, 0x01};
	const uint8_t registers_written[] = {0x10, 0x00, 0x29, 0x00, 0x02};

	reset();
	CHECK_REPLY(write_coil, write_coil);
	CHECK_INT(server.bits[OMNIMODBUS_COILS][213], 1);
	CHECK_REPLY(write_register, write_register);
	CHECK_INT(server.registers[0][41], 0x9B02);
	CHECK_REPLY(write_coils, coils_written);
	CHECK_BYTES(&server.bits[OMNIMODBUS_COILS][70], states, sizeof(states));
	CHECK_REPLY(write_registers, registers_written);
	CHECK_INT(server.registers[0][41], 0x00C3);
	CHECK_INT(server.registers[0][42], 0x8001);
	CHECK_INT(server.registers[0][43], 0);
	CHECK_INT(server.writes, 4);
	CHECK_INT(server.reads, 0);
}

static void a_coil_is_switched_off(void)
{
	const uint8_t request[] = {0x05, 0x00, 0xD5, 0x00, 0x00};

	reset();
	server.bits[OMNIMODBUS_COILS][213] = 1U;
	CHECK_REPLY(request, request);
	CHECK_INT(server.bits[OMNIMODBUS_COILS][213], 0);
}

static void a_mask_write_has_the_format_of_the_specification(void)
{
	/* APS 6.16, register 52 */
	const uint8_t request[] = {0x16, 0x00, 0x33, 0x00, 0xCC, 0x00, 0x71};
	const uint8_t high_byte[] = {0x16, 0x00, 0x33, 0x0F, 0xFF, 0xA0, 0x00};

	reset();
	server.registers[0][51] = 0x001E;
	CHECK_REPLY(request, request);
	CHECK_INT(server.registers[0][51], 0x003D);
	CHECK_REPLY(high_byte, high_byte);
	CHECK_INT(server.registers[0][51], 0xA03D);
}

static void a_read_write_has_the_format_of_the_specification(void)
{
	/* APS 6.17, reads five registers from register 81 and writes three from register 99 */
	const uint8_t request[] = {0x17, 0x00, 0x50, 0x00, 0x05, 0x00, 0x62, 0x00,
				   0x03, 0x06, 0x8A, 0x01, 0x8A, 0x02, 0x8A, 0x03};
	const uint8_t expected[] = {0x17, 0x0A, 0x81, 0x23, 0x04, 0x56,
				    0x00, 0x07, 0x08, 0x90, 0x00, 0xAB};
	const uint16_t registers[] = {0x8123, 0x0456, 0x0007, 0x0890, 0x00AB};

	reset();
	memcpy(&server.registers[0][80], registers, sizeof(registers));
	CHECK_REPLY(request, expected);
	CHECK_INT(server.registers[0][97], 0);
	CHECK_INT(server.registers[0][98], 0x8A01);
	CHECK_INT(server.registers[0][100], 0x8A03);
	CHECK_INT(server.registers[0][101], 0);
}

static void a_register_is_written_before_it_is_read(void)
{
	/* APS 6.17: the write operation is performed before the read. */
	const uint8_t request[] = {0x17, 0x00, 0x03, 0x00, 0x01, 0x00,
				   0x03, 0x00, 0x01, 0x02, 0x12, 0x34};
	const uint8_t expected[] = {0x17, 0x02, 0x12, 0x34};

	reset();
	CHECK_REPLY(request, expected);
}

static void the_server_id_comes_from_the_caller(void)
{
	const uint8_t request[] = {0x11};
	const uint8_t id[] = {0x01, 0xFF, 0x12, 0x34, 0x56};
	const uint8_t expected[] = {0x11, 0x05, 0x01, 0xFF, 0x12, 0x34, 0x56};
	static uint8_t longest[OMNIMODBUS_PDU_MAX - 2U];

	reset();
	server.server_id = id;
	server.server_id_length = sizeof(id);
	CHECK_REPLY(request, expected);
	memset(longest, 0x55, sizeof(longest));
	server.server_id = longest;
	server.server_id_length = sizeof(longest);
	CHECK_INT(handle(request, 1U), OMNIMODBUS_PDU_MAX);
	CHECK_INT(reply[1], OMNIMODBUS_PDU_MAX - 2U);
	CHECK_BYTES(&reply[2], longest, sizeof(longest));
	server.server_id_length = sizeof(longest) + 1U;
	CHECK_INT(exception_of(request, 1U), 4);
	server.server_id_length = 0U;
	CHECK_INT(exception_of(request, 1U), 4);
}

static void every_other_function_code_is_illegal(void)
{
	for (unsigned int code = 0U; code <= 0xFFU; code++) {
		const uint8_t request[] = {(uint8_t)code, 0x00, 0x00, 0x00, 0x01};
		bool known = (code >= 1U && code <= 6U) || (code >= 15U && code <= 17U) ||
			     code == 22U || code == 23U;

		reset();
		if (!known) {
			CHECK_INT(handle(request, sizeof(request)), 2);
			CHECK_INT(reply[0], code | 0x80U);
			CHECK_INT(reply[1], 1);
			CHECK_INT(handle(request, 1U), 2);
			CHECK_INT(server.reads + server.writes, 0);
		} else {
			CHECK(exception_of(request, sizeof(request)) != 1);
		}
	}
}

static void a_missing_callback_gives_exception_1(void)
{
	enum {
		READ_BITS = 1,
		READ_REGISTERS = 2,
		WRITE_COILS = 4,
		WRITE_REGISTERS = 8,
		SERVER_ID = 16,
		ALL = 31,
	};
	static const struct {
		unsigned int needs;
		size_t length;
		uint8_t data[12];
	} requests[] = {
		{READ_BITS, 5, {0x01, 0, 0, 0, 1}},
		{READ_BITS, 5, {0x02, 0, 0, 0, 1}},
		{READ_REGISTERS, 5, {0x03, 0, 0, 0, 1}},
		{READ_REGISTERS, 5, {0x04, 0, 0, 0, 1}},
		{WRITE_COILS, 5, {0x05, 0, 0, 0xFF, 0}},
		{WRITE_REGISTERS, 5, {0x06, 0, 0, 0, 1}},
		{WRITE_COILS, 7, {0x0F, 0, 0, 0, 1, 1, 1}},
		{WRITE_REGISTERS, 8, {0x10, 0, 0, 0, 1, 2, 0, 1}},
		{SERVER_ID, 1, {0x11}},
		{READ_REGISTERS | WRITE_REGISTERS, 7, {0x16, 0, 0, 0, 0, 0, 1}},
		{READ_REGISTERS | WRITE_REGISTERS, 12, {0x17, 0, 0, 0, 1, 0, 0, 0, 1, 2, 0, 1}},
	};
	static const uint8_t id[] = {0x01, 0xFF};

	for (size_t i = 0U; i < sizeof(requests) / sizeof(requests[0]); i++) {
		const uint8_t *request = requests[i].data;

		for (unsigned int missing = 0U; missing <= ALL; missing++) {
			struct omnimodbus_server_callbacks callbacks = fake_callbacks;

			callbacks.read_bits = missing & READ_BITS ? NULL : fake_read_bits;
			callbacks.read_registers =
				missing & READ_REGISTERS ? NULL : fake_read_registers;
			callbacks.write_coils = missing & WRITE_COILS ? NULL : fake_write_coils;
			callbacks.write_registers =
				missing & WRITE_REGISTERS ? NULL : fake_write_registers;
			callbacks.report_server_id =
				missing & SERVER_ID ? NULL : fake_report_server_id;
			reset();
			server.server_id = id;
			server.server_id_length = sizeof(id);
			if ((requests[i].needs & missing) == 0U) {
				(void)handle_with(&callbacks, request, requests[i].length);
				CHECK_INT(reply[0], request[0]);
				continue;
			}
			CHECK_INT(handle_with(&callbacks, request, requests[i].length), 2);
			CHECK_INT(reply[0], request[0] | 0x80);
			CHECK_INT(reply[1], 1);
			/* APS 6: the function code is checked before the length. */
			CHECK_INT(handle_with(&callbacks, request, 1U), 2);
			CHECK_INT(reply[1], 1);
			CHECK_INT(server.reads + server.writes, 0);
		}
	}
}

static void each_quantity_limit_is_kept(void)
{
	static const struct {
		uint8_t function;
		uint16_t max;
		size_t length_of_max;
	} limits[] = {
		{1, 2000, 252}, {2, 2000, 252}, {3, 125, 252},
		{4, 125, 252},  {15, 1968, 5},  {16, 123, 5},
	};
	uint8_t request[300];

	reset();
	for (size_t i = 0U; i < sizeof(limits) / sizeof(limits[0]); i++) {
		uint8_t function = limits[i].function;
		uint16_t max = limits[i].max;

		CHECK_INT(exception_of(request, make_request(request, function, 0, 0)), 3);
		CHECK_INT(exception_of(request, make_request(request, function, 0, 1)), 0);
		CHECK_INT(handle(request, make_request(request, function, 0, max)),
			  limits[i].length_of_max);
		CHECK_INT(reply[0], function);
		CHECK_INT(exception_of(request,
				       make_request(request, function, 0, (uint16_t)(max + 1U))),
			  3);
		CHECK_INT(exception_of(request, make_request(request, function, 0, 0xFFFF)), 3);
	}
	CHECK_INT(server.reads, 8);
	CHECK_INT(server.writes, 4);
}

static void each_quantity_limit_of_read_write_is_kept(void)
{
	uint8_t request[300];

	reset();
	CHECK_INT(exception_of(request, make_read_write(request, 0, 0, 0, 1)), 3);
	CHECK_INT(exception_of(request, make_read_write(request, 0, 126, 0, 1)), 3);
	CHECK_INT(exception_of(request, make_read_write(request, 0, 1, 0, 0)), 3);
	CHECK_INT(exception_of(request, make_read_write(request, 0, 1, 0, 122)), 3);
	CHECK_INT(server.reads + server.writes, 0);
	CHECK_INT(exception_of(request, make_read_write(request, 0, 1, 0, 1)), 0);
	CHECK_INT(make_read_write(request, 0, 125, 0, 121), 252);
	CHECK_INT(handle(request, 252U), 252);
	CHECK_INT(reply[0], 23);
	CHECK_INT(reply[1], 250);
}

static void a_request_stays_inside_65536_addresses(void)
{
	static const uint8_t functions[] = {1, 2, 3, 4, 15, 16};
	uint8_t request[300];

	reset();
	for (size_t i = 0U; i < sizeof(functions); i++) {
		uint8_t function = functions[i];

		CHECK_INT(exception_of(request, make_request(request, function, 0xFFFF, 1)), 0);
		CHECK_INT(exception_of(request, make_request(request, function, 0xFFFF, 2)), 2);
		CHECK_INT(exception_of(request, make_request(request, function, 0xFFFF - 99, 100)),
			  0);
		CHECK_INT(exception_of(request, make_request(request, function, 0xFFFF - 98, 100)),
			  2);
	}
	CHECK_INT(exception_of(request, make_read_write(request, 0xFFFF, 1, 0xFFFF, 1)), 0);
	CHECK_INT(server.reads + server.writes, 15);
	CHECK_INT(exception_of(request, make_read_write(request, 0xFFFF, 2, 0, 1)), 2);
	CHECK_INT(exception_of(request, make_read_write(request, 0, 1, 0xFFFF, 2)), 2);
	CHECK_INT(server.reads + server.writes, 15);
}

static void a_request_of_any_other_length_is_refused(void)
{
	static const struct {
		size_t length;
		uint8_t data[20];
	} requests[] = {
		{5, {0x01, 0x00, 0x25, 0x00, 0x15}},
		{5, {0x02, 0x01, 0x36, 0x00, 0x14}},
		{5, {0x03, 0x02, 0x10, 0x00, 0x03}},
		{5, {0x04, 0x00, 0x21, 0x00, 0x01}},
		{5, {0x05, 0x00, 0xD5, 0xFF, 0x00}},
		{5, {0x06, 0x00, 0x29, 0x9B, 0x02}},
		{8, {0x0F, 0x00, 0x47, 0x00, 0x0B, 0x02, 0xE6, 0x05}},
		{10, {0x10, 0x00, 0x29, 0x00, 0x02, 0x04, 0x00, 0xC3, 0x80, 0x01}},
		{1, {0x11}},
		{7, {0x16, 0x00, 0x33, 0x00, 0xCC, 0x00, 0x71}},
		{16, {0x17, 0, 0x50, 0, 5, 0, 0x62, 0, 3, 6, 0x8A, 1, 0x8A, 2, 0x8A, 3}},
	};
	const uint8_t id[] = {0x01, 0xFF};

	for (size_t i = 0U; i < sizeof(requests) / sizeof(requests[0]); i++) {
		reset();
		server.server_id = id;
		server.server_id_length = sizeof(id);
		CHECK_INT(handle(requests[i].data, 0U), 0);
		for (size_t length = 1U; length <= sizeof(requests[i].data); length++) {
			if (length != requests[i].length) {
				CHECK_INT(exception_of(requests[i].data, length), 3);
			}
		}
		CHECK_INT(server.reads + server.writes, 0);
		CHECK_INT(exception_of(requests[i].data, requests[i].length), 0);
	}
}

static void a_byte_count_must_match_the_quantity(void)
{
	/* Each has the length that its byte count asks for. */
	const uint8_t ten_coils_in_one_byte[] = {0x0F, 0, 0, 0, 10, 1, 0xFF};
	const uint8_t ten_coils_in_three_bytes[] = {0x0F, 0, 0, 0, 10, 3, 0xFF, 0xFF, 0xFF};
	const uint8_t two_registers_in_two_bytes[] = {0x10, 0, 0, 0, 2, 2, 0, 1};
	const uint8_t one_register_in_three_bytes[] = {0x10, 0, 0, 0, 1, 3, 0, 1, 2};
	const uint8_t read_write[] = {0x17, 0, 0, 0, 1, 0, 0, 0, 2, 2, 0, 1};

	reset();
	CHECK_INT(exception_of(ten_coils_in_one_byte, sizeof(ten_coils_in_one_byte)), 3);
	CHECK_INT(exception_of(ten_coils_in_three_bytes, sizeof(ten_coils_in_three_bytes)), 3);
	CHECK_INT(exception_of(two_registers_in_two_bytes, sizeof(two_registers_in_two_bytes)), 3);
	CHECK_INT(exception_of(one_register_in_three_bytes, sizeof(one_register_in_three_bytes)),
		  3);
	CHECK_INT(exception_of(read_write, sizeof(read_write)), 3);
	CHECK_INT(server.writes, 0);
}

static void a_wrong_byte_count_is_refused_when_the_length_is_right(void)
{
	/* Each has the length that its quantity asks for. */
	uint8_t coils[] = {0x0F, 0, 0, 0, 10, 2, 0xFF, 0x03};
	uint8_t registers[] = {0x10, 0, 0, 0, 1, 2, 0, 1};
	uint8_t read_write[] = {0x17, 0, 0, 0, 1, 0, 0, 0, 1, 2, 0, 1};

	reset();
	for (unsigned int bytes = 0U; bytes <= 0xFFU; bytes++) {
		int expected = bytes == 2U ? 0 : 3;

		coils[5] = (uint8_t)bytes;
		registers[5] = (uint8_t)bytes;
		read_write[9] = (uint8_t)bytes;
		CHECK_INT(exception_of(coils, sizeof(coils)), expected);
		CHECK_INT(exception_of(registers, sizeof(registers)), expected);
		CHECK_INT(exception_of(read_write, sizeof(read_write)), expected);
	}
	CHECK_INT(server.writes, 3);
}

static void a_single_coil_takes_only_two_values(void)
{
	static const uint8_t values[][2] = {{0x00, 0x01}, {0x01, 0x00}, {0xFF, 0x01}, {0xFF, 0xFF}};

	reset();
	for (size_t i = 0U; i < sizeof(values) / sizeof(values[0]); i++) {
		const uint8_t request[] = {0x05, 0x00, 0x00, values[i][0], values[i][1]};

		CHECK_INT(exception_of(request, sizeof(request)), 3);
	}
	CHECK_INT(server.writes, 0);
}

static void the_checks_run_in_the_order_of_the_specification(void)
{
	/* APS 6.1, figure 11: function code, quantity, address, execution. Each request has every
	 * fault that is checked later, too. */
	uint8_t request[300];
	size_t length;

	fail_call(1U, 4U);
	length = make_request(request, 1, 0xFFFF, 2001);
	request[0] = 0x07;
	CHECK_INT(exception_of(request, length), 1);
	CHECK_INT(exception_of(request, make_request(request, 1, 0xFFFF, 2001)), 3);
	CHECK_INT(exception_of(request, make_request(request, 1, 0xFFFF, 2000)), 2);
	CHECK_INT(server.reads, 0);
	CHECK_INT(exception_of(request, make_request(request, 1, 0, 2000)), 4);
	CHECK_INT(server.reads, 1);

	/* APS 6.17, figure 27: both ranges before the processing, which starts with a read. */
	fail_call(1U, 4U);
	CHECK_INT(exception_of(request, make_read_write(request, 0xFFFF, 126, 0xFFFF, 2)), 3);
	CHECK_INT(exception_of(request, make_read_write(request, 0xFFFF, 2, 0, 1)), 2);
	CHECK_INT(server.writes, 0);
	CHECK_INT(server.reads, 0);
	CHECK_INT(exception_of(request, make_read_write(request, 0, 1, 0, 1)), 4);
	CHECK_INT(server.reads, 1);
	CHECK_INT(server.writes, 0);
}

/* What a callback returns, and the exception that the client gets; 0 for a normal reply. The low
 * byte of some results of the library is 0, which must not pass for success. */
static const struct {
	enum omnimodbus_result returned;
	uint8_t sent;
} callback_codes[] = {
	{OMNIMODBUS_OK, 0x00},
	{OMNIMODBUS_ILLEGAL_FUNCTION, 0x01},
	{OMNIMODBUS_ILLEGAL_DATA_ADDRESS, 0x02},
	{OMNIMODBUS_SERVER_DEVICE_FAILURE, 0x04},
	{(enum omnimodbus_result)0x07, 0x07},
	{OMNIMODBUS_GATEWAY_TARGET_FAILED, 0x0B},
	{(enum omnimodbus_result)0x0C, 0x04},
	{(enum omnimodbus_result)0xFF, 0x04},
	{OMNIMODBUS_ERROR_MALFORMED, 0x04},
	{OMNIMODBUS_ERROR_FUNCTION_MISMATCH, 0x04},
	{OMNIMODBUS_ERROR_TIMEOUT, 0x04},
	{OMNIMODBUS_PENDING, 0x04},
};
#define CALLBACK_CODES (sizeof(callback_codes) / sizeof(callback_codes[0]))

static void the_client_gets_the_exception_code_of_a_callback(void)
{
	static const uint8_t functions[] = {1, 2, 3, 4, 15, 16};
	const uint8_t coil[] = {0x05, 0x00, 0x00, 0xFF, 0x00};
	const uint8_t single_register[] = {0x06, 0x00, 0x00, 0x00, 0x01};
	uint8_t request[300];

	for (size_t code = 0U; code < CALLBACK_CODES; code++) {
		enum omnimodbus_result returned = callback_codes[code].returned;
		uint8_t sent = callback_codes[code].sent;

		for (size_t i = 0U; i < sizeof(functions); i++) {
			fail_call(1U, returned);
			CHECK_INT(exception_of(request, make_request(request, functions[i], 0, 1)),
				  sent);
		}
		fail_call(1U, returned);
		CHECK_INT(exception_of(coil, sizeof(coil)), sent);
		fail_call(1U, returned);
		CHECK_INT(exception_of(single_register, sizeof(single_register)), sent);
	}
}

/* Code 22 reads and writes, code 23 reads, writes and reads again; each call only follows a good
 * one before it. */
static void each_callback_of_codes_22_and_23_can_refuse(void)
{
	const uint8_t mask[] = {0x16, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01};
	uint8_t request[300];

	for (size_t code = 0U; code < CALLBACK_CODES; code++) {
		enum omnimodbus_result returned = callback_codes[code].returned;
		uint8_t sent = callback_codes[code].sent;

		for (unsigned int call = 1U; call <= 2U; call++) {
			fail_call(call, returned);
			CHECK_INT(exception_of(mask, sizeof(mask)), sent);
			CHECK_INT(server.reads, 1);
			CHECK_INT(server.writes, returned == OMNIMODBUS_OK || call == 2U ? 1 : 0);
		}
		for (unsigned int call = 1U; call <= 3U; call++) {
			fail_call(call, returned);
			CHECK_INT(exception_of(request, make_read_write(request, 0, 1, 0, 1)),
				  sent);
			CHECK_INT(server.reads, returned == OMNIMODBUS_OK || call == 3U ? 2 : 1);
			CHECK_INT(server.writes, returned == OMNIMODBUS_OK || call >= 2U ? 1 : 0);
		}
	}
}

/* A table that ends at address 9, as a callback of an application checks it. */
static enum omnimodbus_result read_ten_registers(const struct omnimodbus_access *access,
						 enum omnimodbus_table table, uint16_t address,
						 uint16_t quantity, uint16_t *registers)
{
	if ((uint32_t)address + quantity > 10U) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	return fake_read_registers(access, table, address, quantity, registers);
}

/* APS 6.17, figure 27: exception 2 comes before the write. */
static void a_refused_read_of_code_23_leaves_the_registers_unwritten(void)
{
	struct omnimodbus_server_callbacks callbacks = fake_callbacks;
	uint8_t request[300];
	size_t length = make_read_write(request, 9, 2, 0, 1);

	callbacks.read_registers = read_ten_registers;
	request[11] = 0x55;
	reset();
	CHECK_INT(handle_with(&callbacks, request, length), 2);
	CHECK_INT(reply[1], 2);
	CHECK_INT(server.registers[0][0], 0);
	CHECK_INT(server.writes, 0);
}

static void unused_bits_of_the_client_do_not_reach_the_table(void)
{
	/* The callback of the test checks that they are zero. */
	const uint8_t request[] = {0x0F, 0x00, 0x00, 0x00, 0x03, 0x01, 0xFF};

	reset();
	CHECK_INT(exception_of(request, sizeof(request)), 0);
	CHECK_INT(server.bits[OMNIMODBUS_COILS][2], 1);
	CHECK_INT(server.bits[OMNIMODBUS_COILS][3], 0);
}

struct refused_write {
	unsigned int calls;
	uint16_t quantity;
};

static enum omnimodbus_result refuse_registers(const struct omnimodbus_access *access,
					       uint16_t address, uint16_t quantity,
					       const uint16_t *registers)
{
	struct refused_write *write = access->context;

	(void)address;
	(void)registers;
	write->calls++;
	write->quantity = quantity;
	return OMNIMODBUS_ILLEGAL_FUNCTION;
}

/* So a callback that refuses can leave the whole block unwritten. */
static void a_refused_block_write_is_one_call(void)
{
	const struct omnimodbus_server_callbacks callbacks = {.write_registers = refuse_registers};
	const uint8_t expected[] = {0x90, 0x01};
	struct refused_write write = {0};
	const struct omnimodbus_access access = {.context = &write};
	uint8_t request[300];
	size_t length = make_request(request, 16U, 0U, OMNIMODBUS_WRITE_REGISTERS_MAX);

	reply = guarded_space(&reply_block, OMNIMODBUS_PDU_MAX);
	CHECK_INT(omnimodbus_server_reply(&callbacks, &access, request, length, reply,
					  OMNIMODBUS_PDU_MAX),
		  sizeof(expected));
	CHECK_BYTES(reply, expected, sizeof(expected));
	CHECK_INT(write.calls, 1);
	CHECK_INT(write.quantity, 123);
}

/* Callbacks that report success and forget to fill the buffer. */
static enum omnimodbus_result forget_bits(const struct omnimodbus_access *access,
					  enum omnimodbus_table table, uint16_t address,
					  uint16_t quantity, uint8_t *bits)
{
	(void)access;
	(void)table;
	(void)address;
	(void)quantity;
	(void)bits;
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result forget_registers(const struct omnimodbus_access *access,
					       enum omnimodbus_table table, uint16_t address,
					       uint16_t quantity, uint16_t *registers)
{
	(void)access;
	(void)table;
	(void)address;
	(void)quantity;
	(void)registers;
	return OMNIMODBUS_OK;
}

static size_t forget_server_id(const struct omnimodbus_access *access, uint8_t *data, size_t size)
{
	(void)access;
	(void)data;
	return size;
}

/* So that old memory never reaches a client. */
static void a_buffer_that_a_callback_leaves_is_zero(void)
{
	static const uint8_t zeros[OMNIMODBUS_PDU_MAX];
	const uint8_t report_id[] = {0x11};
	/* Writes back what it read. */
	const uint8_t mask[] = {0x16, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00};
	struct omnimodbus_server_callbacks callbacks = fake_callbacks;
	uint8_t request[300];

	callbacks.read_bits = forget_bits;
	callbacks.read_registers = forget_registers;
	callbacks.report_server_id = forget_server_id;
	reset();
	memset(server.registers, 0xFF, sizeof(server.registers));
	for (uint8_t function = 1U; function <= 4U; function++) {
		uint16_t quantity = function <= 2U ? 2000U : 125U;
		size_t length = make_request(request, function, 0, quantity);

		/* The good callbacks first, which leave their values on the stack. */
		CHECK_INT(handle(request, length), 252);
		CHECK_INT(handle_with(&callbacks, request, length), 252);
		CHECK_BYTES(&reply[2], zeros, 250U);
	}
	CHECK_INT(handle_with(&callbacks, report_id, sizeof(report_id)), OMNIMODBUS_PDU_MAX);
	CHECK_BYTES(&reply[2], zeros, OMNIMODBUS_PDU_MAX - 2U);
	CHECK_INT(handle(mask, sizeof(mask)), sizeof(mask));
	CHECK_INT(server.registers[0][0], 0xFFFF);
	CHECK_INT(handle_with(&callbacks, mask, sizeof(mask)), sizeof(mask));
	CHECK_INT(server.registers[0][0], 0);
}

static void every_callback_sees_the_unit_and_the_peer(void)
{
	static const struct {
		size_t length;
		uint8_t data[12];
	} requests[] = {
		{5, {0x01, 0, 0, 0, 1}},
		{5, {0x02, 0, 0, 0, 1}},
		{5, {0x03, 0, 0, 0, 1}},
		{5, {0x04, 0, 0, 0, 1}},
		{5, {0x05, 0, 0, 0xFF, 0}},
		{5, {0x06, 0, 0, 0, 1}},
		{7, {0x0F, 0, 0, 0, 1, 1, 1}},
		{8, {0x10, 0, 0, 0, 1, 2, 0, 1}},
		{1, {0x11}},
		{7, {0x16, 0, 0, 0, 0, 0, 1}},
		{12, {0x17, 0, 0, 0, 1, 0, 0, 0, 1, 2, 0, 1}},
	};

	for (size_t i = 0U; i < sizeof(requests) / sizeof(requests[0]); i++) {
		reset();
		(void)handle(requests[i].data, requests[i].length);
		CHECK_INT(server.unit, 17);
		CHECK(server.peer == &peer);
	}
}

/* What other_function does and what it received. */
struct own_function {
	unsigned int calls;
	uint8_t unit;
	uint8_t request[OMNIMODBUS_PDU_MAX];
	size_t request_length;
	size_t reply_size;
	/* Written into the reply, up to its size, and returned. */
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t reply_length;
};

static size_t serve_own_function(const struct omnimodbus_access *access, const uint8_t *request,
				 size_t request_length, uint8_t *data, size_t size)
{
	struct own_function *own = access->context;

	own->calls++;
	own->unit = access->unit;
	memcpy(own->request, request, request_length);
	own->request_length = request_length;
	own->reply_size = size;
	memcpy(data, own->reply, own->reply_length < size ? own->reply_length : size);
	return own->reply_length;
}

static size_t handle_own(struct own_function *own, const uint8_t *request, size_t length)
{
	const struct omnimodbus_server_callbacks callbacks = {.other_function = serve_own_function};
	const struct omnimodbus_access access = {.context = own, .unit = 9U};

	reply = guarded_space(&reply_block, OMNIMODBUS_PDU_MAX);
	memset(reply, 0xEE, OMNIMODBUS_PDU_MAX);
	return omnimodbus_server_reply(&callbacks, &access,
				       guarded_copy(&request_block, request, length), length, reply,
				       OMNIMODBUS_PDU_MAX);
}

static void the_application_serves_other_function_codes(void)
{
	const uint8_t request[] = {0x41, 0x12, 0x34, 0x56};
	struct own_function own = {.reply = {0x41, 0x77, 0x88}, .reply_length = 3U};

	CHECK_INT(handle_own(&own, request, sizeof(request)), 3);
	CHECK_BYTES(reply, own.reply, 3U);
	CHECK_INT(own.calls, 1);
	CHECK_INT(own.unit, 9);
	CHECK_INT(own.request_length, sizeof(request));
	CHECK_BYTES(own.request, request, sizeof(request));
	CHECK_INT(own.reply_size, OMNIMODBUS_PDU_MAX);

	own.reply_length = OMNIMODBUS_PDU_MAX;
	CHECK_INT(handle_own(&own, request, 1U), OMNIMODBUS_PDU_MAX);
	CHECK_BYTES(reply, own.reply, OMNIMODBUS_PDU_MAX);
}

/* 0 and the codes from 0x80 are no function codes of a request (APS 4.1), and a code that the
 * library knows stays with its own callback. */
static void only_other_valid_function_codes_reach_the_application(void)
{
	for (unsigned int code = 0U; code <= 0xFFU; code++) {
		const uint8_t request[] = {(uint8_t)code, 0x00, 0x00, 0x00, 0x01};
		bool known = (code >= 1U && code <= 6U) || (code >= 15U && code <= 17U) ||
			     code == 22U || code == 23U;
		bool other = !known && code >= 1U && code <= 0x7FU;
		struct own_function own = {.reply = {(uint8_t)code}, .reply_length = 1U};

		CHECK_INT(handle_own(&own, request, sizeof(request)), other ? 1 : 2);
		CHECK_INT(own.calls, other ? 1 : 0);
		CHECK_INT(reply[0], other ? code : (code | 0x80U));
		if (!other) {
			CHECK_INT(reply[1], 1);
		}
	}
}

static void the_application_refuses_other_function_codes(void)
{
	const uint8_t request[] = {0x41};
	struct own_function own = {0};

	CHECK_INT(handle_own(&own, request, 1U), 2);
	CHECK_INT(reply[0], 0xC1);
	CHECK_INT(reply[1], 1);
	for (size_t code = 0U; code < CALLBACK_CODES; code++) {
		if ((unsigned int)callback_codes[code].returned > UINT8_MAX) {
			continue;
		}
		own.reply[0] = 0xC1;
		own.reply[1] = (uint8_t)callback_codes[code].returned;
		own.reply_length = 2U;
		CHECK_INT(handle_own(&own, request, 1U), 2);
		CHECK_INT(reply[0], 0xC1);
		/* 0 is no exception code, so a reply with it is a fault of the server. */
		CHECK_INT(reply[1],
			  callback_codes[code].returned == OMNIMODBUS_OK ? 4 : callback_codes[code].sent);
	}
}

static void a_wrong_reply_of_the_application_gives_exception_4(void)
{
	static const struct {
		size_t length;
		uint8_t data[3];
	} replies[] = {
		{OMNIMODBUS_PDU_MAX + 1U, {0x41}},
		{SIZE_MAX, {0x41}},
		{3U, {0x42, 1, 2}},
		{1U, {0xC1}},
		{3U, {0xC1, 2, 0}},
		{2U, {0xC2, 2}},
	};
	const uint8_t request[] = {0x41};

	for (size_t i = 0U; i < sizeof(replies) / sizeof(replies[0]); i++) {
		struct own_function own = {.reply_length = replies[i].length};

		memcpy(own.reply, replies[i].data, sizeof(replies[i].data));
		CHECK_INT(handle_own(&own, request, 1U), 2);
		CHECK_INT(reply[0], 0xC1);
		CHECK_INT(reply[1], 4);
	}
}

static size_t forget_own_function(const struct omnimodbus_access *access, const uint8_t *request,
				  size_t request_length, uint8_t *data, size_t size)
{
	(void)access;
	(void)request_length;
	data[0] = request[0];
	return size;
}

static void a_reply_that_the_application_leaves_is_zero(void)
{
	static const uint8_t zeros[OMNIMODBUS_PDU_MAX];
	const struct omnimodbus_server_callbacks callbacks = {.other_function =
								      forget_own_function};
	const uint8_t request[] = {0x41};

	CHECK_INT(handle_with(&callbacks, request, 1U), OMNIMODBUS_PDU_MAX);
	CHECK_BYTES(&reply[1], zeros, OMNIMODBUS_PDU_MAX - 1U);
}

static void a_small_reply_buffer_stops_the_request(void)
{
	const uint8_t request[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	const struct omnimodbus_access access = {.context = &server};
	uint8_t small[OMNIMODBUS_PDU_MAX - 1U];

	reset();
	CHECK_INT(omnimodbus_server_reply(&fake_callbacks, &access, request, sizeof(request), small,
					  sizeof(small)),
		  0);
	CHECK_INT(server.writes, 0);
}

int main(void)
{
	RUN(reads_have_the_formats_of_the_specification);
	RUN(writes_have_the_formats_of_the_specification);
	RUN(a_coil_is_switched_off);
	RUN(a_mask_write_has_the_format_of_the_specification);
	RUN(a_read_write_has_the_format_of_the_specification);
	RUN(a_register_is_written_before_it_is_read);
	RUN(the_server_id_comes_from_the_caller);
	RUN(every_other_function_code_is_illegal);
	RUN(a_missing_callback_gives_exception_1);
	RUN(each_quantity_limit_is_kept);
	RUN(each_quantity_limit_of_read_write_is_kept);
	RUN(a_request_stays_inside_65536_addresses);
	RUN(a_request_of_any_other_length_is_refused);
	RUN(a_byte_count_must_match_the_quantity);
	RUN(a_wrong_byte_count_is_refused_when_the_length_is_right);
	RUN(a_single_coil_takes_only_two_values);
	RUN(the_checks_run_in_the_order_of_the_specification);
	RUN(the_client_gets_the_exception_code_of_a_callback);
	RUN(each_callback_of_codes_22_and_23_can_refuse);
	RUN(a_refused_read_of_code_23_leaves_the_registers_unwritten);
	RUN(unused_bits_of_the_client_do_not_reach_the_table);
	RUN(a_refused_block_write_is_one_call);
	RUN(a_buffer_that_a_callback_leaves_is_zero);
	RUN(every_callback_sees_the_unit_and_the_peer);
	RUN(the_application_serves_other_function_codes);
	RUN(only_other_valid_function_codes_reach_the_application);
	RUN(the_application_refuses_other_function_codes);
	RUN(a_wrong_reply_of_the_application_gives_exception_4);
	RUN(a_reply_that_the_application_leaves_is_zero);
	RUN(a_small_reply_buffer_stops_the_request);
	return check_result();
}
