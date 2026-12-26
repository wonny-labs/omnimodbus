/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Each expectation starts from the bytes on the line, so that it holds on a CPU of any byte order.
 */
#include "check.h"
#include <omnimodbus/convert.h>
#include <omnimodbus/pdu.h>

/* The bytes of one number on the line, in each order; the letters are 0xA1 for A, 0xB2 for B, 0xC3
 * for C and so on. */
static const struct {
	enum omnimodbus_order order;
	uint8_t bytes[4];
} numbers_32[] = {
	{OMNIMODBUS_ORDER_ABCD, {0xA1, 0xB2, 0xC3, 0xD4}},
	{OMNIMODBUS_ORDER_BADC, {0xB2, 0xA1, 0xD4, 0xC3}},
	{OMNIMODBUS_ORDER_CDAB, {0xC3, 0xD4, 0xA1, 0xB2}},
	{OMNIMODBUS_ORDER_DCBA, {0xD4, 0xC3, 0xB2, 0xA1}},
};

static const struct {
	enum omnimodbus_order order;
	uint8_t bytes[8];
} numbers_64[] = {
	{OMNIMODBUS_ORDER_ABCD, {0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6, 0x07, 0x18}},
	{OMNIMODBUS_ORDER_BADC, {0xB2, 0xA1, 0xD4, 0xC3, 0xF6, 0xE5, 0x18, 0x07}},
	{OMNIMODBUS_ORDER_CDAB, {0x07, 0x18, 0xE5, 0xF6, 0xC3, 0xD4, 0xA1, 0xB2}},
	{OMNIMODBUS_ORDER_DCBA, {0x18, 0x07, 0xF6, 0xE5, 0xD4, 0xC3, 0xB2, 0xA1}},
};

/* -118.625 is -1.853515625 * 2^6: sign 1, exponent 6 + 127 = 0x85, fraction 0x6D4000. */
static const struct {
	enum omnimodbus_order order;
	uint8_t bytes[4];
} floats[] = {
	{OMNIMODBUS_ORDER_ABCD, {0xC2, 0xED, 0x40, 0x00}},
	{OMNIMODBUS_ORDER_BADC, {0xED, 0xC2, 0x00, 0x40}},
	{OMNIMODBUS_ORDER_CDAB, {0x40, 0x00, 0xC2, 0xED}},
	{OMNIMODBUS_ORDER_DCBA, {0x00, 0x40, 0xED, 0xC2}},
};

/* The bytes that a write request puts on the line for these registers. */
static void check_line(const uint16_t *registers, uint16_t quantity, const uint8_t *bytes)
{
	uint8_t pdu[32] = {0};

	CHECK_INT(omnimodbus_request_write_registers(pdu, sizeof(pdu), 16U, 0U, quantity,
						     registers),
		  6U + 2U * quantity);
	CHECK_BYTES(&pdu[6], bytes, 2U * quantity);
}

static void a_number_of_32_bits_has_four_orders(void)
{
	for (size_t i = 0U; i < 4U; i++) {
		uint16_t registers[3] = {0, 0, 0x5555};

		omnimodbus_get_registers(registers, numbers_32[i].bytes, 2U);
		CHECK_INT(omnimodbus_get_uint32(registers, numbers_32[i].order), 0xA1B2C3D4);
		memset(registers, 0, 4U);
		omnimodbus_set_uint32(registers, 0xA1B2C3D4U, numbers_32[i].order);
		check_line(registers, 2U, numbers_32[i].bytes);
		CHECK_INT(registers[2], 0x5555);
	}
}

static void a_number_of_64_bits_has_four_orders(void)
{
	for (size_t i = 0U; i < 4U; i++) {
		uint16_t registers[5] = {0, 0, 0, 0, 0x5555};

		omnimodbus_get_registers(registers, numbers_64[i].bytes, 4U);
		CHECK(omnimodbus_get_uint64(registers, numbers_64[i].order) ==
		      0xA1B2C3D4E5F60718ULL);
		memset(registers, 0, 8U);
		omnimodbus_set_uint64(registers, 0xA1B2C3D4E5F60718ULL, numbers_64[i].order);
		check_line(registers, 4U, numbers_64[i].bytes);
		CHECK_INT(registers[4], 0x5555);
	}
}

static void a_float_has_four_orders(void)
{
	for (size_t i = 0U; i < 4U; i++) {
		uint16_t registers[3] = {0, 0, 0x5555};

		omnimodbus_get_registers(registers, floats[i].bytes, 2U);
		CHECK(omnimodbus_get_float(registers, floats[i].order) == -118.625F);
		memset(registers, 0, 4U);
		omnimodbus_set_float(registers, -118.625F, floats[i].order);
		check_line(registers, 2U, floats[i].bytes);
		CHECK_INT(registers[2], 0x5555);
	}
}

static void signed_numbers_keep_their_sign(void)
{
	uint16_t registers[4];

	omnimodbus_set_uint32(registers, (uint32_t)-2, OMNIMODBUS_ORDER_ABCD);
	CHECK_INT(registers[0], 0xFFFF);
	CHECK_INT(registers[1], 0xFFFE);
	CHECK_INT((int32_t)omnimodbus_get_uint32(registers, OMNIMODBUS_ORDER_ABCD), -2);
	omnimodbus_set_uint64(registers, (uint64_t)INT64_MIN, OMNIMODBUS_ORDER_CDAB);
	CHECK_INT(registers[3], 0x8000);
	CHECK((int64_t)omnimodbus_get_uint64(registers, OMNIMODBUS_ORDER_CDAB) == INT64_MIN);
}

static void a_bit_is_found_by_its_address(void)
{
	/* Bits 0, 3, 7, 8 and 14. */
	const uint8_t bits[] = {0x89, 0x41};

	for (size_t i = 0U; i < 16U; i++) {
		bool expected = i == 0U || i == 3U || i == 7U || i == 8U || i == 14U;

		CHECK_INT(omnimodbus_get_bit(bits, i), expected);
	}
}

static void a_bit_is_set_without_its_neighbours(void)
{
	for (size_t i = 0U; i < 24U; i++) {
		uint8_t zeros[3] = {0x00, 0x00, 0x00};
		uint8_t ones[3] = {0xFF, 0xFF, 0xFF};

		omnimodbus_set_bit(zeros, i, true);
		omnimodbus_set_bit(ones, i, false);
		for (size_t j = 0U; j < 24U; j++) {
			CHECK_INT((zeros[j / 8U] >> (j % 8U)) & 1, i == j);
			CHECK_INT((ones[j / 8U] >> (j % 8U)) & 1, i != j);
		}
		/* Again, which changes nothing. */
		omnimodbus_set_bit(zeros, i, true);
		omnimodbus_set_bit(ones, i, false);
		CHECK_INT(zeros[i / 8U] ^ ones[i / 8U], 0xFF);
	}
}

/* The largest table has 65536 bits. */
static void the_last_bit_of_a_whole_table_is_reached(void)
{
	static uint8_t table[8192];

	omnimodbus_set_bit(table, 65535U, true);
	CHECK_INT(table[8191], 0x80);
	CHECK(omnimodbus_get_bit(table, 65535U));
	CHECK(!omnimodbus_get_bit(table, 65534U));
}

int main(void)
{
	RUN(a_number_of_32_bits_has_four_orders);
	RUN(a_number_of_64_bits_has_four_orders);
	RUN(a_float_has_four_orders);
	RUN(signed_numbers_keep_their_sign);
	RUN(a_bit_is_found_by_its_address);
	RUN(a_bit_is_set_without_its_neighbours);
	RUN(the_last_bit_of_a_whole_table_is_reached);
	return check_result();
}
