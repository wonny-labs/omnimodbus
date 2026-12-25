/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * "MSL" is "MODBUS over Serial Line Specification and Implementation Guide V1.02".
 */
#include "check.h"
#include "guarded.h"
#include <omnimodbus/rtu_frame.h>

/* The CRC of 0B 11 is 0x8CC6, sent low byte first (MSL 2.5.1.2 and 6.2.2). Computed apart from
 * this library. */
static const uint8_t request_frame[] = {0x0B, 0x11, 0xC6, 0x8C};

static struct guarded frame_block;

/* The CRC by polynomial division of the message, bit by bit in the order of the line: another
 * method than the shift register of the module, so that both cannot share a mistake. */
static uint16_t divided_crc(const uint8_t *data, size_t length)
{
	uint8_t bits[8U * OMB_RTU_FRAME_MAX + 16U] = {0};
	uint16_t crc = 0U;

	for (size_t i = 0U; i < 8U * length; i++) {
		bits[i] = (data[i / 8U] >> (i % 8U)) & 1U;
	}
	/* The register starts with ones: the same as the first 16 bits of the message inverted. */
	for (size_t i = 0U; i < 16U; i++) {
		bits[i] ^= 1U;
	}
	for (size_t i = 0U; i < 8U * length; i++) {
		if (bits[i] != 0U) {
			/* x^16 + x^15 + x^2 + 1 */
			bits[i + 1U] ^= 1U;
			bits[i + 14U] ^= 1U;
			bits[i + 16U] ^= 1U;
		}
	}
	for (size_t i = 0U; i < 16U; i++) {
		crc |= (uint16_t)(bits[8U * length + i] << i);
	}
	return crc;
}

static size_t make_frame(uint8_t *frame, uint8_t unit, const uint8_t *pdu, size_t pdu_length)
{
	size_t length = pdu_length + 1U;
	uint16_t crc;

	frame[0] = unit;
	memcpy(&frame[1], pdu, pdu_length);
	crc = divided_crc(frame, length);
	frame[length] = (uint8_t)crc;
	frame[length + 1U] = (uint8_t)(crc >> 8);
	return length + 2U;
}

typedef enum omb_result (*check_function)(const uint8_t *frame, size_t length, uint8_t unit,
					  const uint8_t **pdu, size_t *pdu_length);

static enum omb_result check_with(check_function function, const uint8_t *frame, size_t length,
				  uint8_t unit)
{
	const uint8_t *copy = guarded_copy(&frame_block, frame, length);
	const uint8_t *pdu = frame;
	size_t pdu_length = 99U;
	enum omb_result result = function(copy, length, unit, &pdu, &pdu_length);

	if (result == OMB_OK) {
		CHECK(pdu == &copy[1]);
		CHECK_INT(pdu_length, length - 3U);
	} else {
		CHECK(pdu == NULL);
		CHECK_INT(pdu_length, 0);
	}
	return result;
}

static enum omb_result check(const uint8_t *frame, size_t length, uint8_t unit)
{
	return check_with(omb_rtu_reply_check, frame, length, unit);
}

static enum omb_result check_request(const uint8_t *frame, size_t length, uint8_t unit)
{
	return check_with(omb_rtu_request_check, frame, length, unit);
}

static void the_crc_matches_an_independent_value(void)
{
	uint8_t *frame = guarded_copy(&frame_block, request_frame, sizeof(request_frame));

	CHECK_INT(divided_crc(request_frame, 2U), 0x8CC6);
	memset(&frame[2], 0, 2U);
	frame[0] = 0U;
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(request_frame), 11U, 247U, 1U), 4);
	CHECK_BYTES(frame, request_frame, sizeof(request_frame));
	CHECK_INT(check(request_frame, sizeof(request_frame), 11U), OMB_OK);
}

static void the_crc_of_every_length_is_right(void)
{
	uint8_t expected[OMB_RTU_FRAME_MAX];
	uint8_t pdu[OMB_PDU_MAX];

	for (size_t i = 0U; i < sizeof(pdu); i++) {
		pdu[i] = (uint8_t)(i * 37U + 3U);
	}
	for (size_t pdu_length = 1U; pdu_length <= OMB_PDU_MAX; pdu_length++) {
		size_t length = make_frame(expected, 17U, pdu, pdu_length);
		uint8_t *frame = guarded_space(&frame_block, length);

		memcpy(&frame[1], pdu, pdu_length);
		CHECK_INT(omb_rtu_frame_finish(frame, length, 17U, 247U, pdu_length), length);
		CHECK_BYTES(frame, expected, length);
	}
}

static void a_frame_holds_a_pdu_of_1_to_253_bytes(void)
{
	uint8_t frame[OMB_RTU_FRAME_MAX + 10U] = {0, 3};

	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 0U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 1U), 4);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 253U), 256);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 254U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, SIZE_MAX), 0);
}

static void a_frame_must_fit_into_its_buffer(void)
{
	uint8_t frame[8] = {0, 3};

	CHECK_INT(omb_rtu_frame_finish(frame, 0U, 1U, 247U, 5U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, 7U, 1U, 247U, 5U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, 8U, 1U, 247U, 5U), 8);
}

static void reserved_units_are_refused(void)
{
	uint8_t frame[8] = {0, 3};

	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 5U), 8);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 247U, 247U, 5U), 8);
	for (unsigned int unit = 248U; unit <= 255U; unit++) {
		CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), (uint8_t)unit, 247U, 5U), 0);
	}
}

static void the_caller_chooses_the_highest_unit(void)
{
	uint8_t frame[8] = {0, 3};

	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 248U, 255U, 5U), 8);
	CHECK_INT(frame[0], 248);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 255U, 255U, 5U), 8);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 250U, 250U, 5U), 8);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 251U, 250U, 5U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 9U, 8U, 5U), 0);
	/* The rule for broadcasts does not depend on it. */
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 0U, 255U, 5U), 0);
}

static void only_a_write_is_broadcast(void)
{
	for (unsigned int code = 0U; code <= 0xFFU; code++) {
		uint8_t frame[8] = {0, (uint8_t)code};
		bool write = code == 5U || code == 6U || code == 15U || code == 16U;

		CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 0U, 247U, 5U), write ? 8 : 0);
		CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 5U), 8);
	}
}

static void a_broadcast_has_no_reply(void)
{
	const uint8_t pdu[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	uint8_t frame[8];

	CHECK_INT(check(frame, make_frame(frame, 0U, pdu, 5U), 0U), OMB_ERROR_UNIT_MISMATCH);
	CHECK_INT(check(frame, make_frame(frame, 1U, pdu, 5U), 0U), OMB_ERROR_UNIT_MISMATCH);
}

static void only_the_requested_unit_may_reply(void)
{
	const uint8_t pdu[] = {0x83, 0x02};
	uint8_t frame[8];
	size_t length = make_frame(frame, 17U, pdu, 2U);

	for (unsigned int unit = 0U; unit <= 255U; unit++) {
		CHECK_INT(check(frame, length, (uint8_t)unit),
			  unit == 17U ? OMB_OK : OMB_ERROR_UNIT_MISMATCH);
	}
}

static void every_single_bit_error_is_found(void)
{
	const uint8_t pdu[] = {0x03, 0x06, 0x91, 0xC4, 0x00, 0x00, 0x01, 0x37};
	uint8_t frame[OMB_RTU_FRAME_MAX] = {0};
	uint8_t longest_pdu[OMB_PDU_MAX] = {0x03, 0xFA};
	size_t lengths[] = {make_frame(frame, 17U, pdu, sizeof(pdu)), OMB_RTU_FRAME_MAX};

	for (size_t i = 0U; i < 2U; i++) {
		if (i == 1U) {
			(void)make_frame(frame, 17U, longest_pdu, sizeof(longest_pdu));
		}
		CHECK_INT(check(frame, lengths[i], 17U), OMB_OK);
		for (size_t bit = 0U; bit < 8U * lengths[i]; bit++) {
			frame[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
			CHECK_INT(check(frame, lengths[i], 17U), OMB_ERROR_CHECKSUM);
			frame[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
		}
	}
}

static void a_truncated_frame_is_refused(void)
{
	const uint8_t pdu[] = {0x03, 0x06, 0x91, 0xC4, 0x00, 0x00, 0x01, 0x37};
	uint8_t frame[OMB_RTU_FRAME_MAX];
	size_t length = make_frame(frame, 17U, pdu, sizeof(pdu));

	for (size_t part = 0U; part < length; part++) {
		CHECK_INT(check(frame, part, 17U),
			  part < 4U ? OMB_ERROR_MALFORMED : OMB_ERROR_CHECKSUM);
	}
}

static void a_frame_is_at_most_256_bytes_long(void)
{
	static uint8_t bytes[OMB_RTU_FRAME_MAX + 1U] = {0x11, 0x03};

	CHECK_INT(check(bytes, 257U, 17U), OMB_ERROR_FRAME_TOO_LONG);
	CHECK_INT(check(bytes, 256U, 17U), OMB_ERROR_CHECKSUM);
}

static void a_slave_takes_the_requests_for_its_unit(void)
{
	const uint8_t pdu[] = {0x03, 0x02, 0x10, 0x00, 0x03};
	uint8_t frame[8];
	size_t length = make_frame(frame, 17U, pdu, sizeof(pdu));

	for (unsigned int unit = 0U; unit <= 255U; unit++) {
		CHECK_INT(check_request(frame, length, (uint8_t)unit),
			  unit == 17U ? OMB_OK : OMB_ERROR_UNIT_MISMATCH);
	}
}

static void a_slave_takes_only_writes_as_a_broadcast(void)
{
	for (unsigned int code = 0U; code <= 0xFFU; code++) {
		const uint8_t pdu[] = {(uint8_t)code, 0x00, 0x29, 0x00, 0x01};
		bool write = code == 5U || code == 6U || code == 15U || code == 16U;
		uint8_t frame[8];
		size_t length = make_frame(frame, 0U, pdu, sizeof(pdu));

		CHECK_INT(check_request(frame, length, 17U),
			  write ? OMB_OK : OMB_ERROR_UNIT_MISMATCH);
		CHECK_INT(check_request(frame, length, 0U),
			  write ? OMB_OK : OMB_ERROR_UNIT_MISMATCH);
	}
}

static void a_slave_refuses_damaged_frames(void)
{
	static uint8_t too_long[OMB_RTU_FRAME_MAX + 1U] = {0x11, 0x03};
	const uint8_t pdu[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	uint8_t frame[8];
	size_t length = make_frame(frame, 17U, pdu, sizeof(pdu));

	for (size_t part = 0U; part < length; part++) {
		CHECK_INT(check_request(frame, part, 17U),
			  part < 4U ? OMB_ERROR_MALFORMED : OMB_ERROR_CHECKSUM);
	}
	for (size_t bit = 0U; bit < 8U * length; bit++) {
		frame[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
		CHECK_INT(check_request(frame, length, 17U), OMB_ERROR_CHECKSUM);
		frame[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
	}
	CHECK_INT(check_request(too_long, sizeof(too_long), 17U), OMB_ERROR_FRAME_TOO_LONG);
}

/* The result for these bytes; any other result than OMB_OK must give the length 0. */
static enum omb_result next(const uint8_t *data, size_t length, bool paused, size_t *frame_length)
{
	size_t found = 999U;
	enum omb_result result = omb_rtu_next_frame(
		guarded_copy(&frame_block, data, length), length, paused, &found);

	CHECK((found > 0U) == (result == OMB_OK));
	CHECK(found <= length);
	if (frame_length != NULL) {
		*frame_length = found;
	}
	return result;
}

/* One request and one reply for each public function code (APS 5.1), with our own values. */
static const struct {
	size_t length;
	uint8_t pdu[24];
} public_messages[] = {
	/* APS 6.1 to 6.4 */
	{5, {0x01, 0x00, 0x25, 0x00, 0x15}},
	{5, {0x01, 0x03, 0xB2, 0x4E, 0x16}},
	{5, {0x02, 0x01, 0x36, 0x00, 0x14}},
	{3, {0x02, 0x01, 0x0B}},
	{5, {0x03, 0x02, 0x10, 0x00, 0x03}},
	{8, {0x03, 0x06, 0x91, 0xC4, 0x00, 0x00, 0x01, 0x37}},
	{5, {0x04, 0x00, 0x21, 0x00, 0x01}},
	{4, {0x04, 0x02, 0x8E, 0x07}},
	/* APS 6.5, 6.6: the reply equals the request. */
	{5, {0x05, 0x00, 0xD5, 0xFF, 0x00}},
	{5, {0x06, 0x00, 0x29, 0x9B, 0x02}},
	/* APS 6.7 */
	{1, {0x07}},
	{2, {0x07, 0x5A}},
	/* APS 6.8, bus message count, and echo of two bytes */
	{5, {0x08, 0x00, 0x0B, 0x00, 0x00}},
	{5, {0x08, 0x00, 0x00, 0x3C, 0xC3}},
	/* APS 6.9 */
	{1, {0x0B}},
	{5, {0x0B, 0xFF, 0xFF, 0x02, 0x19}},
	/* APS 6.10, with one event */
	{1, {0x0C}},
	{9, {0x0C, 0x07, 0x00, 0x00, 0x02, 0x19, 0x01, 0x44, 0x20}},
	/* APS 6.11, 6.12 */
	{8, {0x0F, 0x00, 0x47, 0x00, 0x0B, 0x02, 0xE6, 0x05}},
	{5, {0x0F, 0x00, 0x47, 0x00, 0x0B}},
	{10, {0x10, 0x00, 0x29, 0x00, 0x02, 0x04, 0x00, 0xC3, 0x80, 0x01}},
	{5, {0x10, 0x00, 0x29, 0x00, 0x02}},
	/* APS 6.13 */
	{1, {0x11}},
	{6, {0x11, 0x04, 0x2B, 0xFF, 0x07, 0xE3}},
	/* APS 6.14, one group of two registers */
	{9, {0x14, 0x07, 0x06, 0x00, 0x03, 0x00, 0x11, 0x00, 0x02}},
	{8, {0x14, 0x06, 0x05, 0x06, 0x12, 0xAB, 0x34, 0xCD}},
	/* APS 6.15, one register; the reply equals the request. */
	{11, {0x15, 0x09, 0x06, 0x00, 0x03, 0x00, 0x11, 0x00, 0x01, 0x4D, 0x2E}},
	/* APS 6.16; the reply equals the request. */
	{7, {0x16, 0x00, 0x33, 0x00, 0xCC, 0x00, 0x71}},
	/* APS 6.17 */
	{16, {0x17, 0, 0x50, 0, 2, 0, 0x62, 0, 3, 6, 0x8A, 1, 0x8A, 2, 0x8A, 3}},
	{6, {0x17, 0x04, 0x81, 0x23, 0x04, 0x56}},
	/* APS 6.18, two registers in the queue */
	{3, {0x18, 0x03, 0xE7}},
	{9, {0x18, 0x00, 0x06, 0x00, 0x02, 0x0A, 0xF1, 0x0A, 0xF2}},
	/* APS 6.21: no object, one, and two with an empty one */
	{4, {0x2B, 0x0E, 0x01, 0x00}},
	{7, {0x2B, 0x0E, 0x01, 0x01, 0x00, 0x00, 0x00}},
	{12, {0x2B, 0x0E, 0x04, 0x81, 0x00, 0x00, 0x01, 0x02, 0x03, 0x39, 0x2E, 0x34}},
	{14, {0x2B, 0x0E, 0x01, 0x01, 0xFF, 0x02, 0x02, 0x00, 0x00, 0x01, 0x03, 0x70, 0x71, 0x72}},
	/* APS 7 */
	{2, {0x83, 0x02}},
	{2, {0xAB, 0x01}},
	{2, {0xC1, 0x01}},
};
#define PUBLIC_MESSAGES (sizeof(public_messages) / sizeof(public_messages[0]))

static void the_end_of_every_public_message_is_found(void)
{
	const uint8_t next_request[] = {0x11, 0x06, 0x00, 0x29, 0x9B, 0x02, 0x00, 0x00};
	uint8_t bytes[64];

	for (size_t i = 0U; i < PUBLIC_MESSAGES; i++) {
		size_t length =
			make_frame(bytes, 9U, public_messages[i].pdu, public_messages[i].length);
		size_t found;

		for (size_t part = 0U; part < length; part++) {
			CHECK_INT(next(bytes, part, false, NULL), OMB_PENDING);
			if (part > 0U) {
				CHECK(next(bytes, part, true, NULL) != OMB_OK);
				CHECK(next(bytes, part, true, NULL) != OMB_PENDING);
			}
		}
		memcpy(&bytes[length], next_request, sizeof(next_request));
		for (size_t behind = 0U; behind <= sizeof(next_request); behind++) {
			CHECK_INT(next(bytes, length + behind, false, &found), OMB_OK);
			CHECK_INT(found, length);
			CHECK_INT(next(bytes, length + behind, true, &found), OMB_OK);
			CHECK_INT(found, length);
		}
	}
	CHECK_INT(next(bytes, 0U, true, NULL), OMB_PENDING);
}

/* 0xFF as the next byte count would make the message longer than a frame can be. */
static void bytes_behind_the_received_ones_have_no_effect(void)
{
	uint8_t frame[64];

	for (size_t i = 0U; i < PUBLIC_MESSAGES; i++) {
		size_t length =
			make_frame(frame, 9U, public_messages[i].pdu, public_messages[i].length);

		for (size_t part = 0U; part < length; part++) {
			uint8_t bytes[64];
			size_t found;

			memset(bytes, 0xFF, sizeof(bytes));
			memcpy(bytes, frame, part);
			CHECK_INT(omb_rtu_next_frame(bytes, part, false, &found), OMB_PENDING);
		}
	}
}

/* The sanitizer for undefined behaviour finds an access through NULL. */
static void no_bytes_need_no_buffer(void)
{
	size_t found = 999U;

	CHECK_INT(omb_rtu_next_frame(NULL, 0U, false, &found), OMB_PENDING);
	CHECK_INT(omb_rtu_next_frame(NULL, 0U, true, &found), OMB_PENDING);
	CHECK_INT(found, 0);
}

static void the_end_of_every_exception_is_found(void)
{
	for (unsigned int code = 0x80U; code <= 0xFFU; code++) {
		const uint8_t pdu[] = {(uint8_t)code, 0x04};
		uint8_t frame[5];
		size_t found;

		CHECK_INT(next(frame, make_frame(frame, 9U, pdu, 2U), false, &found), OMB_OK);
		CHECK_INT(found, 5);
		frame[4] ^= 1U;
		CHECK_INT(next(frame, 5U, false, NULL), OMB_ERROR_CHECKSUM);
	}
}

static void a_pause_inside_a_frame_ends_it(void)
{
	const uint8_t pdu[] = {0x03, 0x02, 0x10, 0x00, 0x03};
	uint8_t frame[8];

	(void)make_frame(frame, 9U, pdu, sizeof(pdu));
	for (size_t part = 1U; part < sizeof(frame); part++) {
		CHECK_INT(next(frame, part, true, NULL), OMB_ERROR_MALFORMED);
	}
}

/* Known codes, at the first byte where no possible length is left. */
static void damaged_bytes_are_refused_at_the_longest_possible_length(void)
{
	static const struct {
		size_t longest;
		uint8_t data[12];
	} damaged[] = {
		/* Request 8; a reply of 0x02 bytes would be 7. */
		{8, {9, 0x03, 0x02, 0x10, 0x00, 0x03, 0xAA, 0xAA}},
		/* A reply of 8 bytes would be 13, which is longer than the request. */
		{13, {9, 0x03, 0x08, 0x10, 0x00, 0x03, 0xAA, 0xAA}},
		/* A reply of 252 bytes does not fit into a frame, so only the request is left. */
		{8, {9, 0x03, 0xFC, 0x10, 0x00, 0x03, 0xAA, 0xAA}},
		{8, {9, 0x06, 0x00, 0x29, 0x9B, 0x02, 0xAA, 0xAA}},
		{5, {9, 0x07, 0x5A, 0xAA, 0xAA}},
		{10, {9, 0x16, 0x00, 0x33, 0x00, 0xCC, 0x00, 0x71, 0xAA, 0xAA}},
		{11, {9, 0x10, 0x00, 0x29, 0x00, 0x01, 0x02, 0x12, 0x34, 0xAA, 0xAA}},
		/* The first object ends behind the end of a frame. */
		{10, {9, 0x2B, 0x0E, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0xF5}},
	};

	for (size_t i = 0U; i < sizeof(damaged) / sizeof(damaged[0]); i++) {
		uint8_t bytes[16] = {0};

		memcpy(bytes, damaged[i].data, sizeof(damaged[i].data));
		CHECK_INT(next(bytes, damaged[i].longest - 1U, false, NULL), OMB_PENDING);
		CHECK_INT(next(bytes, damaged[i].longest, false, NULL), OMB_ERROR_CHECKSUM);
		CHECK_INT(next(bytes, damaged[i].longest, true, NULL), OMB_ERROR_CHECKSUM);
	}
}

/* Each of the last bytes decides whether the list of objects goes on. */
static void the_list_of_objects_may_fill_the_longest_frame(void)
{
	/* Unit, 7 bytes before the list, and one object of 244 bytes. */
	uint8_t pdu[OMB_PDU_MAX] = {0x2B, 0x0E, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 244};
	uint8_t frame[OMB_RTU_FRAME_MAX];
	size_t found;

	CHECK_INT(make_frame(frame, 9U, pdu, sizeof(pdu)), 256);
	CHECK_INT(next(frame, 255U, false, NULL), OMB_PENDING);
	CHECK_INT(next(frame, 256U, false, &found), OMB_OK);
	CHECK_INT(found, 256);
	/* One object more than the frame can hold, which the length of the first one shows. */
	pdu[6] = 2U;
	CHECK_INT(make_frame(frame, 9U, pdu, sizeof(pdu)), 256);
	CHECK_INT(next(frame, 9U, false, NULL), OMB_PENDING);
	CHECK_INT(next(frame, 10U, false, NULL), OMB_ERROR_CHECKSUM);
	CHECK_INT(next(frame, 256U, false, NULL), OMB_ERROR_CHECKSUM);
}

/* The codes whose length is not known, with a PDU of 6 bytes. */
static const uint8_t pdus_without_a_length[][6] = {
	{0x00, 1, 2, 3, 4, 5},
	{0x09, 1, 2, 3, 4, 5},
	{0x41, 1, 2, 3, 4, 5},
	{0x7F, 1, 2, 3, 4, 5},
	/* Echo of 3 bytes, and the CANopen interface. */
	{0x08, 0, 0, 3, 4, 5},
	{0x2B, 0x0D, 2, 3, 4, 5},
};

static void a_message_of_unknown_length_ends_at_a_pause(void)
{
	const uint8_t request[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	uint8_t bytes[32];
	size_t found;

	for (size_t i = 0U; i < sizeof(pdus_without_a_length) / 6U; i++) {
		size_t length = make_frame(bytes, 9U, pdus_without_a_length[i], 6U);
		size_t both;

		for (size_t part = 0U; part <= length; part++) {
			CHECK_INT(next(bytes, part, false, NULL), OMB_PENDING);
		}
		CHECK_INT(next(bytes, 1U, true, NULL), OMB_ERROR_MALFORMED);
		CHECK_INT(next(bytes, length - 1U, true, NULL), OMB_ERROR_CHECKSUM);
		CHECK_INT(next(bytes, length, true, &found), OMB_OK);
		CHECK_INT(found, length);
		/* A request right behind it makes both unreadable. */
		both = length + make_frame(&bytes[length], 17U, request, sizeof(request));
		CHECK_INT(next(bytes, both, false, NULL), OMB_PENDING);
		CHECK_INT(next(bytes, both, true, NULL), OMB_ERROR_CHECKSUM);
	}
}

static void a_message_of_unknown_length_has_at_most_256_bytes(void)
{
	uint8_t pdu[OMB_PDU_MAX] = {0x41};
	uint8_t bytes[OMB_RTU_FRAME_MAX + 1U] = {0};
	size_t found;

	CHECK_INT(make_frame(bytes, 9U, pdu, sizeof(pdu)), 256);
	CHECK_INT(next(bytes, 256U, false, NULL), OMB_PENDING);
	CHECK_INT(next(bytes, 256U, true, &found), OMB_OK);
	CHECK_INT(found, 256);
	CHECK_INT(next(bytes, 257U, false, NULL), OMB_ERROR_FRAME_TOO_LONG);
	CHECK_INT(next(bytes, 257U, true, NULL), OMB_ERROR_FRAME_TOO_LONG);
}

/* What a slave with unit 17 does with one block after another: the receive buffer of the design. */
struct slave {
	uint8_t buffer[264];
	size_t length;
	unsigned int other_units;
	unsigned int requests;
};

static void slave_receives(struct slave *slave, const uint8_t *data, size_t length)
{
	size_t frame_length;

	CHECK(length <= sizeof(slave->buffer) - slave->length);
	memcpy(&slave->buffer[slave->length], data, length);
	slave->length += length;
	while (next(slave->buffer, slave->length, false, &frame_length) == OMB_OK) {
		const uint8_t *pdu;
		size_t pdu_length;

		if (omb_rtu_request_check(slave->buffer, frame_length, 17U, &pdu, &pdu_length) ==
		    OMB_OK) {
			CHECK_INT(pdu_length, 5);
			CHECK_INT(pdu[0], 6);
			slave->requests++;
		} else {
			slave->other_units++;
		}
		slave->length -= frame_length;
		memmove(slave->buffer, &slave->buffer[frame_length], slave->length);
	}
}

/* SER-3: the longest reply of another unit and then a request for this one, in one block, in blocks
 * of every size and in single bytes. */
static void a_request_behind_the_reply_of_another_unit_is_found(void)
{
	const uint8_t request[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	uint8_t reply[252] = {0x03, 250};
	uint8_t line[263];
	size_t length;

	for (size_t i = 2U; i < sizeof(reply); i++) {
		reply[i] = (uint8_t)(i * 91U + 5U);
	}
	length = make_frame(line, 9U, reply, sizeof(reply));
	CHECK_INT(length, 255);
	length += make_frame(&line[length], 17U, request, sizeof(request));
	CHECK_INT(length, sizeof(line));
	for (size_t block = 1U; block <= length; block++) {
		struct slave slave = {0};

		for (size_t start = 0U; start < length; start += block) {
			size_t left = length - start;

			slave_receives(&slave, &line[start], left < block ? left : block);
		}
		CHECK_INT(slave.other_units, 1);
		CHECK_INT(slave.requests, 1);
		CHECK_INT(slave.length, 0);
	}
}

int main(void)
{
	RUN(the_crc_matches_an_independent_value);
	RUN(the_crc_of_every_length_is_right);
	RUN(a_frame_holds_a_pdu_of_1_to_253_bytes);
	RUN(a_frame_must_fit_into_its_buffer);
	RUN(reserved_units_are_refused);
	RUN(the_caller_chooses_the_highest_unit);
	RUN(only_a_write_is_broadcast);
	RUN(a_broadcast_has_no_reply);
	RUN(only_the_requested_unit_may_reply);
	RUN(every_single_bit_error_is_found);
	RUN(a_truncated_frame_is_refused);
	RUN(a_frame_is_at_most_256_bytes_long);
	RUN(a_slave_takes_the_requests_for_its_unit);
	RUN(a_slave_takes_only_writes_as_a_broadcast);
	RUN(a_slave_refuses_damaged_frames);
	RUN(the_end_of_every_public_message_is_found);
	RUN(bytes_behind_the_received_ones_have_no_effect);
	RUN(no_bytes_need_no_buffer);
	RUN(the_end_of_every_exception_is_found);
	RUN(a_pause_inside_a_frame_ends_it);
	RUN(damaged_bytes_are_refused_at_the_longest_possible_length);
	RUN(the_list_of_objects_may_fill_the_longest_frame);
	RUN(a_message_of_unknown_length_ends_at_a_pause);
	RUN(a_message_of_unknown_length_has_at_most_256_bytes);
	RUN(a_request_behind_the_reply_of_another_unit_is_found);
	return check_result();
}
