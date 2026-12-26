/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The byte vectors are our own, in the formats of "MODBUS Application Protocol Specification
 * V1.1b3" (APS); each names the section that defines its format.
 */
#include "check.h"
#include "guarded.h"
#include <omnimodbus/pdu.h>

struct bytes {
	size_t length;
	uint8_t data[32];
};

struct exchange {
	struct bytes request;
	struct bytes reply;
};

/* One exchange for each code that the client uses, in the order of the codes. */
static const struct exchange examples[] = {
	/* APS 6.1 */
	{{5, {0x01, 0x00, 0x25, 0x00, 0x15}}, {5, {0x01, 0x03, 0xB2, 0x4E, 0x16}}},
	/* APS 6.2 */
	{{5, {0x02, 0x01, 0x36, 0x00, 0x14}}, {5, {0x02, 0x03, 0x9D, 0xE3, 0x0B}}},
	/* APS 6.3 */
	{{5, {0x03, 0x02, 0x10, 0x00, 0x03}},
	 {8, {0x03, 0x06, 0x91, 0xC4, 0x00, 0x00, 0x01, 0x37}}},
	/* APS 6.4 */
	{{5, {0x04, 0x00, 0x21, 0x00, 0x01}}, {4, {0x04, 0x02, 0x8E, 0x07}}},
	/* APS 6.5 */
	{{5, {0x05, 0x00, 0xD5, 0xFF, 0x00}}, {5, {0x05, 0x00, 0xD5, 0xFF, 0x00}}},
	/* APS 6.6 */
	{{5, {0x06, 0x00, 0x29, 0x9B, 0x02}}, {5, {0x06, 0x00, 0x29, 0x9B, 0x02}}},
	/* APS 6.11 */
	{{8, {0x0F, 0x00, 0x47, 0x00, 0x0B, 0x02, 0xE6, 0x05}},
	 {5, {0x0F, 0x00, 0x47, 0x00, 0x0B}}},
	/* APS 6.12 */
	{{10, {0x10, 0x00, 0x29, 0x00, 0x02, 0x04, 0x00, 0xC3, 0x80, 0x01}},
	 {5, {0x10, 0x00, 0x29, 0x00, 0x02}}},
	/* APS 6.13 */
	{{1, {0x11}}, {6, {0x11, 0x04, 0x2B, 0xFF, 0x07, 0xE3}}},
	/* APS 6.16 */
	{{7, {0x16, 0x00, 0x33, 0x00, 0xCC, 0x00, 0x71}},
	 {7, {0x16, 0x00, 0x33, 0x00, 0xCC, 0x00, 0x71}}},
	/* APS 6.17, reads two registers from register 81 and writes three from register 99 */
	{{16, {0x17, 0x00, 0x50, 0x00, 0x02, 0x00, 0x62, 0x00, 0x03, 0x06, 0x8A, 0x01, 0x8A, 0x02,
	       0x8A, 0x03}},
	 {6, {0x17, 0x04, 0x81, 0x23, 0x04, 0x56}}},
};

#define EXAMPLES (sizeof(examples) / sizeof(examples[0]))

/* The replies with a byte count and values; the others repeat a part of the request. */
static bool is_read(const struct exchange *example)
{
	uint8_t function = example->request.data[0];

	return function <= 4U || function == 17U || function == 23U;
}

static struct guarded request_block;
static struct guarded reply_block;
static struct guarded values_block;

static enum omnimodbus_result check(const struct bytes *request, const uint8_t *reply,
				    size_t length, const uint8_t **data)
{
	return omnimodbus_reply_check(guarded_copy(&request_block, request->data, request->length),
				      request->length, guarded_copy(&reply_block, reply, length),
				      length, data);
}

/* The result for a reply that must be refused: it may hand out no data. */
static enum omnimodbus_result refused(const struct bytes *request, const uint8_t *reply,
				      size_t length)
{
	const uint8_t *data = reply;
	enum omnimodbus_result result = check(request, reply, length, &data);

	CHECK(data == NULL);
	return result;
}

static void check_request(const uint8_t *pdu, size_t length, const struct bytes *expected)
{
	CHECK_INT(length, expected->length);
	CHECK_BYTES(pdu, expected->data, expected->length);
}

static void requests_have_the_formats_of_the_specification(void)
{
	const uint8_t coil_on[] = {0x01};
	const uint8_t coils[] = {0xE6, 0x05};
	const uint16_t one_register[] = {0x9B02};
	const uint16_t two_registers[] = {0x00C3, 0x8001};
	const uint16_t three_registers[] = {0x8A01, 0x8A02, 0x8A03};
	uint8_t pdu[OMNIMODBUS_PDU_MAX] = {0};

	check_request(pdu, omnimodbus_request_read(pdu, sizeof(pdu), 1, 0x25, 0x15),
		      &examples[0].request);
	check_request(pdu, omnimodbus_request_read(pdu, sizeof(pdu), 2, 0x136, 0x14),
		      &examples[1].request);
	check_request(pdu, omnimodbus_request_read(pdu, sizeof(pdu), 3, 0x210, 3),
		      &examples[2].request);
	check_request(pdu, omnimodbus_request_read(pdu, sizeof(pdu), 4, 0x21, 1),
		      &examples[3].request);
	check_request(pdu, omnimodbus_request_write_coils(pdu, sizeof(pdu), 5, 0xD5, 1, coil_on),
		      &examples[4].request);
	check_request(
		pdu, omnimodbus_request_write_registers(pdu, sizeof(pdu), 6, 0x29, 1, one_register),
		&examples[5].request);
	check_request(pdu, omnimodbus_request_write_coils(pdu, sizeof(pdu), 15, 0x47, 11, coils),
		      &examples[6].request);
	check_request(pdu,
		      omnimodbus_request_write_registers(pdu, sizeof(pdu), 16, 0x29, 2,
							 two_registers),
		      &examples[7].request);
	check_request(pdu, omnimodbus_request_report_server_id(pdu, sizeof(pdu)),
		      &examples[8].request);
	check_request(pdu,
		      omnimodbus_request_mask_write_register(pdu, sizeof(pdu), 0x33, 0xCC, 0x71),
		      &examples[9].request);
	check_request(pdu,
		      omnimodbus_request_write_read_registers(pdu, sizeof(pdu), 0x62, 3,
							      three_registers, 0x50, 2),
		      &examples[10].request);
}

static void single_coil_off_is_zero(void)
{
	const uint8_t other_bits_only[] = {0xFE};
	const uint8_t expected[] = {0x05, 0x00, 0xD5, 0x00, 0x00};
	uint8_t pdu[OMNIMODBUS_PDU_MAX] = {0};

	CHECK_INT(omnimodbus_request_write_coils(pdu, sizeof(pdu), 5, 0xD5, 1, other_bits_only), 5);
	CHECK_BYTES(pdu, expected, 5U);
}

static void unused_bits_of_a_request_are_zero(void)
{
	const uint8_t all_ones[] = {0xFF, 0xFF};
	uint8_t pdu[OMNIMODBUS_PDU_MAX] = {0};

	CHECK_INT(omnimodbus_request_write_coils(pdu, sizeof(pdu), 15, 0, 10, all_ones), 8);
	CHECK_INT(pdu[6], 0xFF);
	CHECK_INT(pdu[7], 0x03);
}

/* The length of a request for this quantity, with values from a block that ends after them. */
static size_t request_length(uint8_t function, uint16_t address, uint16_t quantity)
{
	uint8_t pdu[OMNIMODBUS_PDU_MAX];
	void *values;

	switch (function) {
	case 5:
	case 15:
		values = guarded_space(&values_block, OMNIMODBUS_BITS_TO_BYTES(quantity));
		memset(values, 0xFF, OMNIMODBUS_BITS_TO_BYTES(quantity));
		return omnimodbus_request_write_coils(pdu, sizeof(pdu), function, address, quantity,
						      values);
	case 6:
	case 16:
		values = guarded_space(&values_block, quantity * sizeof(uint16_t));
		memset(values, 0xFF, quantity * sizeof(uint16_t));
		return omnimodbus_request_write_registers(pdu, sizeof(pdu), function, address,
							  quantity, values);
	default:
		return omnimodbus_request_read(pdu, sizeof(pdu), function, address, quantity);
	}
}

static void each_quantity_limit_is_kept(void)
{
	static const struct {
		uint8_t function;
		uint16_t max;
		size_t length_of_one;
		size_t length_of_max;
	} limits[] = {
		{1, 2000, 5, 5}, {2, 2000, 5, 5}, {3, 125, 5, 5},     {4, 125, 5, 5},
		{5, 1, 5, 5},    {6, 1, 5, 5},    {15, 1968, 7, 252}, {16, 123, 8, 252},
	};

	for (size_t i = 0U; i < sizeof(limits) / sizeof(limits[0]); i++) {
		CHECK_INT(request_length(limits[i].function, 0, 0), 0);
		CHECK_INT(request_length(limits[i].function, 0, 1), limits[i].length_of_one);
		CHECK_INT(request_length(limits[i].function, 0, limits[i].max),
			  limits[i].length_of_max);
		CHECK_INT(request_length(limits[i].function, 0, (uint16_t)(limits[i].max + 1U)), 0);
	}
	CHECK_INT(request_length(1, 0, 0xFFFF), 0);
}

/* The length of a code 23 request, with values from a block that ends after them. */
static size_t write_read_length(uint16_t write_address, uint16_t write_quantity,
				uint16_t read_address, uint16_t read_quantity)
{
	uint8_t pdu[OMNIMODBUS_PDU_MAX];
	void *values = guarded_space(&values_block, write_quantity * sizeof(uint16_t));

	memset(values, 0xFF, write_quantity * sizeof(uint16_t));
	return omnimodbus_request_write_read_registers(pdu, sizeof(pdu), write_address,
						       write_quantity, values, read_address,
						       read_quantity);
}

static void each_quantity_limit_of_write_read_is_kept(void)
{
	CHECK_INT(write_read_length(0, 1, 0, 1), 12);
	CHECK_INT(write_read_length(0, 121, 0, 125), 252);
	CHECK_INT(write_read_length(0, 0, 0, 1), 0);
	CHECK_INT(write_read_length(0, 122, 0, 1), 0);
	CHECK_INT(write_read_length(0, 1, 0, 0), 0);
	CHECK_INT(write_read_length(0, 1, 0, 126), 0);
}

static void a_write_read_stays_inside_65536_addresses(void)
{
	CHECK_INT(write_read_length(0xFFFF, 1, 0xFFFF, 1), 12);
	CHECK_INT(write_read_length(0xFFFF, 2, 0, 1), 0);
	CHECK_INT(write_read_length(0, 1, 0xFFFF, 2), 0);
	CHECK_INT(write_read_length(0xFFFF - 120, 121, 0xFFFF - 124, 125), 252);
	CHECK_INT(write_read_length(0xFFFF - 119, 121, 0, 1), 0);
	CHECK_INT(write_read_length(0, 1, 0xFFFF - 123, 125), 0);
}

static void a_request_stays_inside_65536_addresses(void)
{
	static const uint8_t functions[] = {1, 2, 3, 4, 15, 16};

	for (size_t i = 0U; i < sizeof(functions); i++) {
		CHECK(request_length(functions[i], 0xFFFF, 1) > 0U);
		CHECK_INT(request_length(functions[i], 0xFFFF, 2), 0);
		CHECK(request_length(functions[i], 0xFFFF - 99, 100) > 0U);
		CHECK_INT(request_length(functions[i], 0xFFFF - 98, 100), 0);
	}
	CHECK_INT(request_length(5, 0xFFFF, 1), 5);
	CHECK_INT(request_length(6, 0xFFFF, 1), 5);
}

static void a_function_code_of_another_call_is_refused(void)
{
	const uint8_t coils[2] = {0};
	const uint16_t registers[1] = {0};
	uint8_t pdu[OMNIMODBUS_PDU_MAX];

	for (unsigned int code = 0U; code <= 0xFFU; code++) {
		uint8_t function = (uint8_t)code;

		CHECK((omnimodbus_request_read(pdu, sizeof(pdu), function, 0, 1) > 0U) ==
		      (code >= 1U && code <= 4U));
		CHECK((omnimodbus_request_write_coils(pdu, sizeof(pdu), function, 0, 1, coils) >
		       0U) == (code == 5U || code == 15U));
		CHECK((omnimodbus_request_write_registers(pdu, sizeof(pdu), function, 0, 1,
							  registers) > 0U) ==
		      (code == 6U || code == 16U));
	}
}

static void a_request_needs_a_buffer_of_its_length(void)
{
	const uint8_t coils[] = {0xE6, 0x05};
	const uint16_t registers[] = {0x00C3, 0x8001};

	for (size_t size = 0U; size <= 16U; size++) {
		uint8_t *pdu = guarded_space(&request_block, size);

		CHECK_INT(omnimodbus_request_read(pdu, size, 3, 0, 1), size >= 5U ? 5 : 0);
		CHECK_INT(omnimodbus_request_write_coils(pdu, size, 5, 0, 1, coils),
			  size >= 5U ? 5 : 0);
		CHECK_INT(omnimodbus_request_write_coils(pdu, size, 15, 0, 10, coils),
			  size >= 8U ? 8 : 0);
		CHECK_INT(omnimodbus_request_write_registers(pdu, size, 6, 0, 1, registers),
			  size >= 5U ? 5 : 0);
		CHECK_INT(omnimodbus_request_write_registers(pdu, size, 16, 0, 2, registers),
			  size >= 10U ? 10 : 0);
		CHECK_INT(omnimodbus_request_report_server_id(pdu, size), size >= 1U ? 1 : 0);
		CHECK_INT(omnimodbus_request_mask_write_register(pdu, size, 0, 0, 0),
			  size >= 7U ? 7 : 0);
		CHECK_INT(omnimodbus_request_write_read_registers(pdu, size, 0, 2, registers, 0, 1),
			  size >= 14U ? 14 : 0);
	}
}

static void replies_in_the_formats_of_the_specification_are_accepted(void)
{
	for (size_t i = 0U; i < EXAMPLES; i++) {
		const uint8_t *data = NULL;
		const struct bytes *reply = &examples[i].reply;

		CHECK_INT(check(&examples[i].request, reply->data, reply->length, &data),
			  OMNIMODBUS_OK);
		if (is_read(&examples[i])) {
			CHECK(data != NULL &&
			      memcmp(data, &reply->data[2], reply->length - 2U) == 0);
		} else {
			CHECK(data == NULL);
		}
	}
}

static void the_largest_replies_are_accepted(void)
{
	const struct bytes coils = {5, {0x01, 0x00, 0x00, 0x07, 0xD0}};
	const struct bytes registers = {5, {0x03, 0x00, 0x00, 0x00, 0x7D}};
	const struct bytes server_id = {1, {0x11}};
	const struct bytes write_read = {12, {0x17, 0, 0, 0, 0x7D, 0, 0, 0, 1, 2, 0, 1}};
	uint8_t reply[OMNIMODBUS_PDU_MAX] = {0x01, 250};
	const uint8_t *data;

	CHECK_INT(check(&coils, reply, 252U, &data), OMNIMODBUS_OK);
	CHECK(data != NULL);
	reply[0] = 0x03;
	CHECK_INT(check(&registers, reply, 252U, &data), OMNIMODBUS_OK);
	CHECK(data != NULL);
	reply[0] = 0x17;
	CHECK_INT(check(&write_read, reply, 252U, &data), OMNIMODBUS_OK);
	CHECK(data != NULL);
	reply[0] = 0x11;
	reply[1] = 251;
	CHECK_INT(check(&server_id, reply, OMNIMODBUS_PDU_MAX, &data), OMNIMODBUS_OK);
	CHECK(data != NULL);
}

/* The device chooses the length, so only the byte count tells whether the reply is whole. */
static void a_server_id_has_at_least_one_byte(void)
{
	const struct bytes request = {1, {0x11}};
	const uint8_t nothing[] = {0x11, 0x00};
	const uint8_t one_byte[] = {0x11, 0x01, 0xFF};
	const uint8_t *data;

	CHECK_INT(refused(&request, nothing, 2U), OMNIMODBUS_ERROR_MALFORMED);
	CHECK_INT(check(&request, one_byte, 3U, &data), OMNIMODBUS_OK);
	CHECK(data != NULL && data[0] == 0xFF);
}

/* The device chooses the byte count, so only the limit of a PDU stops 252 to 255. */
static void a_reply_is_at_most_253_bytes_long(void)
{
	const struct bytes request = {1, {0x11}};
	uint8_t reply[257] = {0x11};
	const uint8_t *data;

	for (size_t length = 253U; length <= sizeof(reply); length++) {
		reply[1] = (uint8_t)(length - 2U);
		if (length == 253U) {
			CHECK_INT(check(&request, reply, length, &data), OMNIMODBUS_OK);
		} else {
			CHECK_INT(refused(&request, reply, length), OMNIMODBUS_ERROR_MALFORMED);
		}
	}
}

static void a_reply_of_any_other_length_is_refused(void)
{
	for (size_t i = 0U; i < EXAMPLES; i++) {
		const struct bytes *reply = &examples[i].reply;

		for (size_t length = 0U; length <= sizeof(reply->data); length++) {
			if (length != reply->length) {
				CHECK_INT(refused(&examples[i].request, reply->data, length),
					  OMNIMODBUS_ERROR_MALFORMED);
			}
		}
	}
}

static void a_reply_with_one_wrong_field_is_refused(void)
{
	for (size_t i = 0U; i < EXAMPLES; i++) {
		const struct bytes *reply = &examples[i].reply;
		/* Function and byte count of a read; the whole reply to a write, which repeats
		 * bytes of the request. */
		size_t fields = is_read(&examples[i]) ? 2U : reply->length;

		for (size_t field = 0U; field < fields; field++) {
			for (unsigned int bit = 0U; bit < 8U; bit++) {
				uint8_t wrong[32];

				memcpy(wrong, reply->data, sizeof(wrong));
				wrong[field] ^= (uint8_t)(1U << bit);
				if (field == 0U && bit == 7U) {
					/* This is an exception reply, of the wrong length. */
					CHECK_INT(refused(&examples[i].request, wrong,
							  reply->length),
						  OMNIMODBUS_ERROR_MALFORMED);
				} else {
					CHECK_INT(refused(&examples[i].request, wrong,
							  reply->length),
						  field == 0U ? OMNIMODBUS_ERROR_FUNCTION_MISMATCH
							      : OMNIMODBUS_ERROR_MALFORMED);
				}
			}
		}
	}
}

static void a_reply_for_another_quantity_is_refused(void)
{
	const uint8_t two_registers[] = {0x03, 0x04, 0x91, 0xC4, 0x00, 0x00};
	const uint8_t four_bytes[] = {0x01, 0x04, 0xB2, 0x4E, 0x16, 0x00};

	CHECK_INT(refused(&examples[2].request, two_registers, 6U), OMNIMODBUS_ERROR_MALFORMED);
	CHECK_INT(refused(&examples[0].request, four_bytes, 6U), OMNIMODBUS_ERROR_MALFORMED);
}

static void an_exception_reply_returns_its_code(void)
{
	/* APS 7 */
	const struct bytes request = {5, {0x01, 0x07, 0xD2, 0x00, 0x01}};
	const uint8_t reply[] = {0x81, 0x02};

	CHECK_INT(refused(&request, reply, 2U), OMNIMODBUS_ILLEGAL_DATA_ADDRESS);
	for (size_t i = 0U; i < EXAMPLES; i++) {
		for (unsigned int code = 0U; code <= 0xFFU; code++) {
			const uint8_t exception[] = {(uint8_t)(examples[i].request.data[0] | 0x80U),
						     (uint8_t)code};

			/* 0 could be read as success, and APS 7 defines no code above 0x0B. */
			CHECK_INT(refused(&examples[i].request, exception, 2U),
				  code >= 1U && code <= 0x0BU ? (int)code
							      : OMNIMODBUS_ERROR_MALFORMED);
		}
	}
}

static void an_exception_reply_must_match_too(void)
{
	const uint8_t other_function[] = {0x84, 0x02};
	const uint8_t exception[] = {0x83, 0x02, 0x00};

	CHECK_INT(refused(&examples[2].request, other_function, 2U),
		  OMNIMODBUS_ERROR_FUNCTION_MISMATCH);
	CHECK_INT(refused(&examples[2].request, exception, 1U), OMNIMODBUS_ERROR_MALFORMED);
	CHECK_INT(refused(&examples[2].request, exception, 3U), OMNIMODBUS_ERROR_MALFORMED);
}

static void a_reply_to_no_client_request_is_refused(void)
{
	const struct bytes empty_request = {0, {0}};
	const struct bytes other_function = {5, {0x07, 0x00, 0x00, 0x00, 0x01}};

	/* A request that ends before the fields that the check needs. */
	for (size_t i = 0U; i < EXAMPLES; i++) {
		const struct bytes *reply = &examples[i].reply;
		struct bytes request = examples[i].request;
		size_t needed = request.data[0] == 17U ? 1U : request.data[0] == 22U ? 7U : 5U;

		for (request.length = 1U; request.length < needed; request.length++) {
			CHECK_INT(refused(&request, reply->data, reply->length),
				  OMNIMODBUS_ERROR_MALFORMED);
		}
	}
	CHECK_INT(refused(&empty_request, examples[2].reply.data, 8U), OMNIMODBUS_ERROR_MALFORMED);
	CHECK_INT(refused(&other_function, other_function.data, 5U), OMNIMODBUS_ERROR_MALFORMED);
}

static void copied_bits_end_at_the_quantity(void)
{
	const uint8_t from[] = {0xFF, 0xFF, 0xFF};
	uint8_t to[] = {0xAA, 0xAA, 0xAA};

	omnimodbus_copy_bits(to, from, 0U);
	CHECK_INT(to[0], 0xAA);
	omnimodbus_copy_bits(to, from, 1U);
	CHECK_INT(to[0], 0x01);
	CHECK_INT(to[1], 0xAA);
	omnimodbus_copy_bits(to, from, 8U);
	CHECK_INT(to[0], 0xFF);
	CHECK_INT(to[1], 0xAA);
	omnimodbus_copy_bits(to, from, 9U);
	CHECK_INT(to[1], 0x01);
	CHECK_INT(to[2], 0xAA);
}

static void a_whole_table_of_bits_is_copied(void)
{
	static uint8_t from[8192];
	static uint8_t to[8193];
	const uint8_t untouched = 0xAA;

	memset(from, 0xFF, sizeof(from));
	for (size_t quantity = 65528U; quantity <= 65536U; quantity++) {
		memset(to, untouched, sizeof(to));
		omnimodbus_copy_bits(to, from, quantity);
		CHECK_BYTES(to, from, 8191U);
		CHECK_INT(to[8191], quantity == 65528U ? untouched : 0xFF >> (65536U - quantity));
		CHECK_INT(to[8192], untouched);
	}
}

static void registers_are_high_byte_first(void)
{
	const uint8_t data[] = {0x91, 0xC4, 0x00, 0x00, 0x01, 0x37};
	uint16_t registers[4] = {9, 9, 9, 9};

	omnimodbus_get_registers(registers, data, 3U);
	CHECK_INT(registers[0], 37316);
	CHECK_INT(registers[1], 0);
	CHECK_INT(registers[2], 311);
	CHECK_INT(registers[3], 9);
}

int main(void)
{
	RUN(requests_have_the_formats_of_the_specification);
	RUN(single_coil_off_is_zero);
	RUN(unused_bits_of_a_request_are_zero);
	RUN(each_quantity_limit_is_kept);
	RUN(each_quantity_limit_of_write_read_is_kept);
	RUN(a_write_read_stays_inside_65536_addresses);
	RUN(a_request_stays_inside_65536_addresses);
	RUN(a_function_code_of_another_call_is_refused);
	RUN(a_request_needs_a_buffer_of_its_length);
	RUN(replies_in_the_formats_of_the_specification_are_accepted);
	RUN(the_largest_replies_are_accepted);
	RUN(a_server_id_has_at_least_one_byte);
	RUN(a_reply_is_at_most_253_bytes_long);
	RUN(a_reply_of_any_other_length_is_refused);
	RUN(a_reply_with_one_wrong_field_is_refused);
	RUN(a_reply_for_another_quantity_is_refused);
	RUN(an_exception_reply_returns_its_code);
	RUN(an_exception_reply_must_match_too);
	RUN(a_reply_to_no_client_request_is_refused);
	RUN(copied_bits_end_at_the_quantity);
	RUN(a_whole_table_of_bits_is_copied);
	RUN(registers_are_high_byte_first);
	return check_result();
}
