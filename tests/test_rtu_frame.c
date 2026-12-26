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
	uint8_t bits[8U * OMNIMODBUS_RTU_FRAME_MAX + 16U] = {0};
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

static enum omnimodbus_result check(const uint8_t *frame, size_t length, uint8_t unit)
{
	const uint8_t *copy = guarded_copy(&frame_block, frame, length);
	const uint8_t *pdu = frame;
	size_t pdu_length = 99U;
	enum omnimodbus_result result =
		omnimodbus_rtu_reply_check(copy, length, unit, &pdu, &pdu_length);

	if (result == OMNIMODBUS_OK) {
		CHECK(pdu == &copy[1]);
		CHECK_INT(pdu_length, length - 3U);
	} else {
		CHECK(pdu == NULL);
		CHECK_INT(pdu_length, 0);
	}
	return result;
}

/* The result for a slave of this unit, and the bytes that it may remove. */
static enum omnimodbus_result next(const uint8_t *data, size_t length,
				   enum omnimodbus_rtu_line line, uint8_t unit, size_t *used)
{
	const uint8_t *copy = guarded_copy(&frame_block, data, length);
	struct omnimodbus_rtu_request request = {99U, data, 99U};
	enum omnimodbus_result result =
		omnimodbus_rtu_next_request(copy, length, line, unit, used, &request);

	CHECK(*used <= length);
	if (result == OMNIMODBUS_OK) {
		CHECK(line != OMNIMODBUS_RTU_ACTIVE);
		CHECK_INT(*used, length);
		/* The last frame of the bytes, whose CRC follows the PDU. */
		CHECK(request.pdu + request.pdu_length + 2U == copy + length);
		CHECK_INT(request.unit, request.pdu[-1]);
		CHECK(request.unit == unit || request.unit == 0U);
	} else {
		CHECK(request.pdu == NULL);
		CHECK_INT(request.pdu_length, 0);
		CHECK(result == OMNIMODBUS_PENDING || *used == length);
		CHECK(line != OMNIMODBUS_RTU_PAUSED || *used == length);
	}
	return result;
}

static void the_crc_matches_an_independent_value(void)
{
	uint8_t *frame = guarded_copy(&frame_block, request_frame, sizeof(request_frame));

	CHECK_INT(divided_crc(request_frame, 2U), 0x8CC6);
	memset(&frame[2], 0, 2U);
	frame[0] = 0U;
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(request_frame), 11U, 247U, 1U), 4);
	CHECK_BYTES(frame, request_frame, sizeof(request_frame));
	CHECK_INT(check(request_frame, sizeof(request_frame), 11U), OMNIMODBUS_OK);
}

static void the_crc_of_every_length_is_right(void)
{
	uint8_t expected[OMNIMODBUS_RTU_FRAME_MAX];
	uint8_t pdu[OMNIMODBUS_PDU_MAX];

	for (size_t i = 0U; i < sizeof(pdu); i++) {
		pdu[i] = (uint8_t)(i * 37U + 3U);
	}
	for (size_t pdu_length = 1U; pdu_length <= OMNIMODBUS_PDU_MAX; pdu_length++) {
		size_t length = make_frame(expected, 17U, pdu, pdu_length);
		uint8_t *frame = guarded_space(&frame_block, length);

		memcpy(&frame[1], pdu, pdu_length);
		CHECK_INT(omnimodbus_rtu_frame_finish(frame, length, 17U, 247U, pdu_length),
			  length);
		CHECK_BYTES(frame, expected, length);
	}
}

static void a_frame_holds_a_pdu_of_1_to_253_bytes(void)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX + 10U] = {0, 3};

	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 0U), 0);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 1U), 4);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 253U), 256);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 254U), 0);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, SIZE_MAX), 0);
}

static void a_frame_must_fit_into_its_buffer(void)
{
	uint8_t frame[8] = {0, 3};

	CHECK_INT(omnimodbus_rtu_frame_finish(frame, 0U, 1U, 247U, 5U), 0);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, 7U, 1U, 247U, 5U), 0);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, 8U, 1U, 247U, 5U), 8);
}

static void reserved_units_are_refused(void)
{
	uint8_t frame[8] = {0, 3};

	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 5U), 8);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 247U, 247U, 5U), 8);
	for (unsigned int unit = 248U; unit <= 255U; unit++) {
		CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), (uint8_t)unit, 247U,
						      5U),
			  0);
	}
}

static void the_caller_chooses_the_highest_unit(void)
{
	uint8_t frame[8] = {0, 3};

	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 248U, 255U, 5U), 8);
	CHECK_INT(frame[0], 248);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 255U, 255U, 5U), 8);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 250U, 250U, 5U), 8);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 251U, 250U, 5U), 0);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 9U, 8U, 5U), 0);
	/* The rule for broadcasts does not depend on it. */
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 0U, 255U, 5U), 0);
}

static void only_a_write_is_broadcast(void)
{
	for (unsigned int code = 0U; code <= 0xFFU; code++) {
		uint8_t frame[8] = {0, (uint8_t)code};
		bool write = code == 5U || code == 6U || code == 15U || code == 16U;

		CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 0U, 247U, 5U),
			  write ? 8 : 0);
		CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), 1U, 247U, 5U), 8);
	}
}

static void a_broadcast_has_no_reply(void)
{
	const uint8_t pdu[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	uint8_t frame[8];

	CHECK_INT(check(frame, make_frame(frame, 0U, pdu, 5U), 0U), OMNIMODBUS_ERROR_UNIT_MISMATCH);
	CHECK_INT(check(frame, make_frame(frame, 1U, pdu, 5U), 0U), OMNIMODBUS_ERROR_UNIT_MISMATCH);
}

static void only_the_requested_unit_may_reply(void)
{
	const uint8_t pdu[] = {0x83, 0x02};
	uint8_t frame[8];
	size_t length = make_frame(frame, 17U, pdu, 2U);

	for (unsigned int unit = 0U; unit <= 255U; unit++) {
		CHECK_INT(check(frame, length, (uint8_t)unit),
			  unit == 17U ? OMNIMODBUS_OK : OMNIMODBUS_ERROR_UNIT_MISMATCH);
	}
}

static void every_single_bit_error_is_found(void)
{
	const uint8_t pdu[] = {0x03, 0x06, 0x91, 0xC4, 0x00, 0x00, 0x01, 0x37};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX] = {0};
	uint8_t longest_pdu[OMNIMODBUS_PDU_MAX] = {0x03, 0xFA};
	size_t lengths[] = {make_frame(frame, 17U, pdu, sizeof(pdu)), OMNIMODBUS_RTU_FRAME_MAX};

	for (size_t i = 0U; i < 2U; i++) {
		if (i == 1U) {
			(void)make_frame(frame, 17U, longest_pdu, sizeof(longest_pdu));
		}
		CHECK_INT(check(frame, lengths[i], 17U), OMNIMODBUS_OK);
		for (size_t bit = 0U; bit < 8U * lengths[i]; bit++) {
			frame[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
			CHECK_INT(check(frame, lengths[i], 17U), OMNIMODBUS_ERROR_CHECKSUM);
			frame[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
		}
	}
}

static void a_truncated_frame_is_refused(void)
{
	const uint8_t pdu[] = {0x03, 0x06, 0x91, 0xC4, 0x00, 0x00, 0x01, 0x37};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	size_t length = make_frame(frame, 17U, pdu, sizeof(pdu));

	for (size_t part = 0U; part < length; part++) {
		CHECK_INT(check(frame, part, 17U),
			  part < 4U ? OMNIMODBUS_ERROR_MALFORMED : OMNIMODBUS_ERROR_CHECKSUM);
	}
}

static void a_frame_is_at_most_256_bytes_long(void)
{
	static uint8_t bytes[OMNIMODBUS_RTU_FRAME_MAX + 1U] = {0x11, 0x03};

	CHECK_INT(check(bytes, 257U, 17U), OMNIMODBUS_ERROR_FRAME_TOO_LONG);
	CHECK_INT(check(bytes, 256U, 17U), OMNIMODBUS_ERROR_CHECKSUM);
}

static void a_slave_takes_the_requests_for_its_unit(void)
{
	const uint8_t pdu[] = {0x03, 0x02, 0x10, 0x00, 0x03};
	uint8_t frame[8];
	size_t length = make_frame(frame, 17U, pdu, sizeof(pdu));
	size_t used;

	for (unsigned int unit = 0U; unit <= 255U; unit++) {
		CHECK_INT(next(frame, length, OMNIMODBUS_RTU_PAUSED, (uint8_t)unit, &used),
			  unit == 17U ? OMNIMODBUS_OK : OMNIMODBUS_PENDING);
	}
}

static void a_slave_takes_only_writes_as_a_broadcast(void)
{
	for (unsigned int code = 0U; code <= 0xFFU; code++) {
		/* As long as this code needs: 2 coils, 1 register, or 5 bytes. */
		uint8_t pdu[8] = {(uint8_t)code, 0x00, 0x29, 0x00, 0x01, 0x02, 0x12, 0x34};
		bool write = code == 5U || code == 6U || code == 15U || code == 16U;
		uint8_t frame[11];
		size_t length =
			make_frame(frame, 0U, pdu, code == 15U || code == 16U ? 8U : 5U);
		size_t used;

		CHECK((next(frame, length, OMNIMODBUS_RTU_PAUSED, 17U, &used) == OMNIMODBUS_OK) ==
		      write);
		CHECK((next(frame, length, OMNIMODBUS_RTU_PAUSED, 0U, &used) == OMNIMODBUS_OK) ==
		      write);
	}
}

/* A request waits for the pause, and is dropped when other bytes come first. */
static void a_request_counts_only_at_a_pause(void)
{
	const uint8_t pdu[] = {0x06, 0x00, 0x29, 0x9B, 0x02};

	for (unsigned int unit = 0U; unit <= 17U; unit += 17U) {
		uint8_t bytes[17] = {0};
		size_t length = make_frame(bytes, (uint8_t)unit, pdu, sizeof(pdu));
		size_t used;

		CHECK_INT(next(bytes, length, OMNIMODBUS_RTU_ACTIVE, 17U, &used),
			  OMNIMODBUS_PENDING);
		CHECK_INT(used, 0);
		CHECK_INT(next(bytes, length, OMNIMODBUS_RTU_PAUSED, 17U, &used), OMNIMODBUS_OK);
		CHECK_INT(next(bytes, length + 1U, OMNIMODBUS_RTU_ACTIVE, 17U, &used),
			  OMNIMODBUS_PENDING);
		CHECK_INT(used, length);
		CHECK_INT(next(bytes, length + 1U, OMNIMODBUS_RTU_PAUSED, 17U, &used),
			  OMNIMODBUS_ERROR_MALFORMED);
		/* Two of them: only the last one counts, which next() checks. */
		(void)make_frame(&bytes[length], (uint8_t)unit, pdu, sizeof(pdu));
		CHECK_INT(next(bytes, 2U * length, OMNIMODBUS_RTU_PAUSED, 17U, &used),
			  OMNIMODBUS_OK);
	}
}

/* 3.5 characters of silence are enough when no longer frame can start with these bytes. */
static void a_request_that_can_go_on_waits_longer(void)
{
	static const struct {
		size_t length;
		enum omnimodbus_result silent;
		uint8_t pdu[8];
	} requests[] = {
		{5, OMNIMODBUS_OK, {0x06, 0x00, 0x29, 0x9B, 0x02}},
		{8, OMNIMODBUS_OK, {0x10, 0x00, 0x29, 0x00, 0x01, 0x02, 0x12, 0x34}},
		/* As a reply, 3 and 4 bytes of data: the frame has 8 and 9 bytes. */
		{5, OMNIMODBUS_OK, {0x03, 0x03, 0x10, 0x00, 0x03}},
		{5, OMNIMODBUS_PENDING, {0x03, 0x04, 0x10, 0x00, 0x03}},
		/* The reply has one byte more. */
		{1, OMNIMODBUS_PENDING, {0x07}},
		/* An echo of any length, and a code that is not public. */
		{5, OMNIMODBUS_PENDING, {0x08, 0x00, 0x00, 0x12, 0x34}},
		{5, OMNIMODBUS_PENDING, {0x41, 0x00, 0x00, 0x12, 0x34}},
	};

	for (size_t i = 0U; i < sizeof(requests) / sizeof(requests[0]); i++) {
		uint8_t frame[11];
		size_t length = make_frame(frame, 17U, requests[i].pdu, requests[i].length);
		size_t used;

		CHECK_INT(next(frame, length, OMNIMODBUS_RTU_ACTIVE, 17U, &used),
			  OMNIMODBUS_PENDING);
		CHECK_INT(used, 0);
		CHECK_INT(next(frame, length, OMNIMODBUS_RTU_SILENT, 17U, &used),
			  requests[i].silent);
		CHECK_INT(used, requests[i].silent == OMNIMODBUS_OK ? length : 0U);
		CHECK_INT(next(frame, length, OMNIMODBUS_RTU_PAUSED, 17U, &used), OMNIMODBUS_OK);
		/* Silence inside a frame is no error yet. */
		CHECK_INT(next(frame, length - 1U, OMNIMODBUS_RTU_SILENT, 17U, &used),
			  OMNIMODBUS_PENDING);
	}
}

/* One request and one reply for each public function code (APS 5.1), with our own values. */
static const struct {
	size_t length;
	/* Whether a slave may take it for a request, from its length. */
	bool request;
	uint8_t pdu[24];
} public_messages[] = {
	/* APS 6.1 to 6.4 */
	{5, true, {0x01, 0x00, 0x25, 0x00, 0x15}},
	{5, true, {0x01, 0x03, 0xB2, 0x4E, 0x16}},
	{5, true, {0x02, 0x01, 0x36, 0x00, 0x14}},
	{3, false, {0x02, 0x01, 0x0B}},
	{5, true, {0x03, 0x02, 0x10, 0x00, 0x03}},
	{8, false, {0x03, 0x06, 0x91, 0xC4, 0x00, 0x00, 0x01, 0x37}},
	{5, true, {0x04, 0x00, 0x21, 0x00, 0x01}},
	{4, false, {0x04, 0x02, 0x8E, 0x07}},
	/* APS 6.5, 6.6: the reply equals the request. */
	{5, true, {0x05, 0x00, 0xD5, 0xFF, 0x00}},
	{5, true, {0x06, 0x00, 0x29, 0x9B, 0x02}},
	/* APS 6.7 */
	{1, true, {0x07}},
	{2, false, {0x07, 0x5A}},
	/* APS 6.8, bus message count */
	{5, true, {0x08, 0x00, 0x0B, 0x00, 0x00}},
	/* APS 6.9 */
	{1, true, {0x0B}},
	{5, false, {0x0B, 0xFF, 0xFF, 0x02, 0x19}},
	/* APS 6.10, with one event */
	{1, true, {0x0C}},
	{9, false, {0x0C, 0x07, 0x00, 0x00, 0x02, 0x19, 0x01, 0x44, 0x20}},
	/* APS 6.11, 6.12 */
	{8, true, {0x0F, 0x00, 0x47, 0x00, 0x0B, 0x02, 0xE6, 0x05}},
	{5, false, {0x0F, 0x00, 0x47, 0x00, 0x0B}},
	{10, true, {0x10, 0x00, 0x29, 0x00, 0x02, 0x04, 0x00, 0xC3, 0x80, 0x01}},
	{5, false, {0x10, 0x00, 0x29, 0x00, 0x02}},
	/* APS 6.13 */
	{1, true, {0x11}},
	{6, false, {0x11, 0x04, 0x2B, 0xFF, 0x07, 0xE3}},
	/* APS 6.14, one group of two registers */
	{9, true, {0x14, 0x07, 0x06, 0x00, 0x03, 0x00, 0x11, 0x00, 0x02}},
	{8, true, {0x14, 0x06, 0x05, 0x06, 0x12, 0xAB, 0x34, 0xCD}},
	/* APS 6.15, one register; the reply equals the request. */
	{11, true, {0x15, 0x09, 0x06, 0x00, 0x03, 0x00, 0x11, 0x00, 0x01, 0x4D, 0x2E}},
	/* APS 6.16; the reply equals the request. */
	{7, true, {0x16, 0x00, 0x33, 0x00, 0xCC, 0x00, 0x71}},
	/* APS 6.17 */
	{16, true, {0x17, 0, 0x50, 0, 2, 0, 0x62, 0, 3, 6, 0x8A, 1, 0x8A, 2, 0x8A, 3}},
	{6, false, {0x17, 0x04, 0x81, 0x23, 0x04, 0x56}},
	/* APS 6.18, two registers in the queue */
	{3, true, {0x18, 0x03, 0xE7}},
	{9, false, {0x18, 0x00, 0x06, 0x00, 0x02, 0x0A, 0xF1, 0x0A, 0xF2}},
	/* APS 6.21: no object, one, and two with an empty one */
	{4, true, {0x2B, 0x0E, 0x01, 0x00}},
	{7, false, {0x2B, 0x0E, 0x01, 0x01, 0x00, 0x00, 0x00}},
	{12, false, {0x2B, 0x0E, 0x04, 0x81, 0x00, 0x00, 0x01, 0x02, 0x03, 0x39, 0x2E, 0x34}},
	{14, false, {0x2B, 0x0E, 0x01, 0x01, 0xFF, 0x02, 0x02, 0x00, 0x00, 0x01, 0x03, 0x70, 0x71,
		     0x72}},
	/* APS 7 */
	{2, false, {0x83, 0x02}},
	{2, false, {0xAB, 0x01}},
	{2, false, {0xC1, 0x01}},
};
#define PUBLIC_MESSAGES (sizeof(public_messages) / sizeof(public_messages[0]))

static void the_end_of_every_public_message_is_found(void)
{
	const uint8_t request[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	uint8_t bytes[64];
	size_t used;

	for (size_t i = 0U; i < PUBLIC_MESSAGES; i++) {
		size_t length =
			make_frame(bytes, 9U, public_messages[i].pdu, public_messages[i].length);

		for (size_t part = 0U; part < length; part++) {
			CHECK_INT(next(bytes, part, OMNIMODBUS_RTU_ACTIVE, 17U, &used),
				  OMNIMODBUS_PENDING);
			CHECK_INT(used, 0);
			if (part > 0U) {
				enum omnimodbus_result result =
					next(bytes, part, OMNIMODBUS_RTU_PAUSED, 17U, &used);

				/* A shorter length may be whole, but its CRC is wrong. */
				CHECK(result == OMNIMODBUS_ERROR_MALFORMED ||
				      result == OMNIMODBUS_ERROR_CHECKSUM);
			}
		}
		CHECK_INT(next(bytes, length, OMNIMODBUS_RTU_PAUSED, 17U, &used),
			  OMNIMODBUS_PENDING);
		CHECK_INT(next(bytes, length, OMNIMODBUS_RTU_PAUSED, 9U, &used),
			  public_messages[i].request ? OMNIMODBUS_OK : OMNIMODBUS_PENDING);
		length += make_frame(&bytes[length], 17U, request, sizeof(request));
		CHECK_INT(next(bytes, length, OMNIMODBUS_RTU_PAUSED, 17U, &used), OMNIMODBUS_OK);
	}
}

/* Whether the message is a reply: marked as no request, or equal to its request. */
static bool is_reply(size_t message)
{
	static const uint8_t equal[] = {0x05, 0x06, 0x08, 0x15, 0x16};

	return !public_messages[message].request ||
	       memchr(equal, public_messages[message].pdu[0], sizeof(equal)) != NULL;
}

/* A master that receives only what is missing gets the whole reply, and no byte of what follows. */
static void a_master_knows_how_many_bytes_are_missing(void)
{
	for (size_t i = 0U; i < PUBLIC_MESSAGES; i++) {
		uint8_t frame[64];
		size_t length =
			make_frame(frame, 9U, public_messages[i].pdu, public_messages[i].length);
		size_t have = 0U;
		size_t missing;

		if (!is_reply(i)) {
			continue;
		}
		while ((missing = omnimodbus_rtu_reply_missing(
				guarded_copy(&frame_block, frame, have), have)) > 0U) {
			CHECK(missing <= length - have);
			if (missing > length - have) {
				break;
			}
			have += missing;
		}
		CHECK_INT(have, length);
		/* In single bytes: never 0 before the end, and never too many. */
		for (size_t part = 0U; part < length; part++) {
			missing = omnimodbus_rtu_reply_missing(
				guarded_copy(&frame_block, frame, part), part);
			CHECK(missing >= 1U && missing <= length - part);
		}
	}
}

static void a_reply_that_cannot_be_whole_misses_nothing(void)
{
	/* 252 bytes of data do not fit into a frame. */
	const uint8_t too_many[] = {9, 0x03, 0xFC, 0x10, 0x00};
	const uint8_t longest[] = {9, 0x11, 0xFB};

	CHECK_INT(omnimodbus_rtu_reply_missing(too_many, sizeof(too_many)), 0);
	CHECK_INT(omnimodbus_rtu_reply_missing(longest, sizeof(longest)), 253);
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
			struct omnimodbus_rtu_request request;
			size_t used;

			memset(bytes, 0xFF, sizeof(bytes));
			memcpy(bytes, frame, part);
			CHECK_INT(omnimodbus_rtu_next_request(bytes, part, OMNIMODBUS_RTU_ACTIVE,
							      17U, &used, &request),
				  OMNIMODBUS_PENDING);
		}
	}
}

/* The sanitizer for undefined behaviour finds an access through NULL. */
static void no_bytes_need_no_buffer(void)
{
	struct omnimodbus_rtu_request request;
	size_t used = 999U;

	CHECK_INT(omnimodbus_rtu_next_request(NULL, 0U, OMNIMODBUS_RTU_ACTIVE, 17U, &used,
					      &request),
		  OMNIMODBUS_PENDING);
	CHECK_INT(omnimodbus_rtu_next_request(NULL, 0U, OMNIMODBUS_RTU_PAUSED, 17U, &used,
					      &request),
		  OMNIMODBUS_PENDING);
	CHECK_INT(used, 0);
}

static void the_end_of_every_exception_is_found(void)
{
	for (unsigned int code = 0x80U; code <= 0xFFU; code++) {
		const uint8_t pdu[] = {(uint8_t)code, 0x04};
		uint8_t frame[5];
		size_t used;

		CHECK_INT(next(frame, make_frame(frame, 9U, pdu, 2U), OMNIMODBUS_RTU_ACTIVE, 9U,
			       &used),
			  OMNIMODBUS_PENDING);
		CHECK_INT(used, 5);
		frame[4] ^= 1U;
		CHECK_INT(next(frame, 5U, OMNIMODBUS_RTU_ACTIVE, 9U, &used),
			  OMNIMODBUS_ERROR_CHECKSUM);
	}
}

static void a_pause_inside_a_frame_ends_it(void)
{
	const uint8_t pdu[] = {0x03, 0x02, 0x10, 0x00, 0x03};
	uint8_t frame[8];
	size_t used;

	(void)make_frame(frame, 9U, pdu, sizeof(pdu));
	for (size_t part = 1U; part < sizeof(frame); part++) {
		CHECK_INT(next(frame, part, OMNIMODBUS_RTU_PAUSED, 9U, &used),
			  OMNIMODBUS_ERROR_MALFORMED);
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
		size_t used;

		memcpy(bytes, damaged[i].data, sizeof(damaged[i].data));
		CHECK_INT(next(bytes, damaged[i].longest - 1U, OMNIMODBUS_RTU_ACTIVE, 9U, &used),
			  OMNIMODBUS_PENDING);
		CHECK_INT(next(bytes, damaged[i].longest, OMNIMODBUS_RTU_ACTIVE, 9U, &used),
			  OMNIMODBUS_ERROR_CHECKSUM);
		CHECK_INT(next(bytes, damaged[i].longest, OMNIMODBUS_RTU_PAUSED, 9U, &used),
			  OMNIMODBUS_ERROR_CHECKSUM);
	}
}

/* Each of the last bytes decides whether the list of objects goes on. */
static void the_list_of_objects_may_fill_the_longest_frame(void)
{
	/* Unit, 7 bytes before the list, and one object of 244 bytes. */
	uint8_t pdu[OMNIMODBUS_PDU_MAX] = {0x2B, 0x0E, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 244};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	size_t found;

	CHECK_INT(make_frame(frame, 9U, pdu, sizeof(pdu)), 256);
	CHECK_INT(next(frame, 255U, OMNIMODBUS_RTU_ACTIVE, 17U, &found), OMNIMODBUS_PENDING);
	CHECK_INT(found, 0);
	CHECK_INT(next(frame, 256U, OMNIMODBUS_RTU_ACTIVE, 17U, &found), OMNIMODBUS_PENDING);
	CHECK_INT(found, 256);
	/* One object more than the frame can hold, which the length of the first one shows. */
	pdu[6] = 2U;
	CHECK_INT(make_frame(frame, 9U, pdu, sizeof(pdu)), 256);
	CHECK_INT(next(frame, 9U, OMNIMODBUS_RTU_ACTIVE, 17U, &found), OMNIMODBUS_PENDING);
	CHECK_INT(next(frame, 10U, OMNIMODBUS_RTU_ACTIVE, 17U, &found), OMNIMODBUS_ERROR_CHECKSUM);
}

/* The codes whose length is not known. */
static const struct {
	size_t length;
	uint8_t pdu[6];
} unknown_messages[] = {
	{6, {0x00, 1, 2, 3, 4, 5}},
	{6, {0x09, 1, 2, 3, 4, 5}},
	{6, {0x41, 1, 2, 3, 4, 5}},
	{6, {0x7F, 1, 2, 3, 4, 5}},
	/* Echo of no byte, of 2 and of 3 bytes, and the CANopen interface. */
	{3, {0x08, 0, 0}},
	{5, {0x08, 0, 0, 3, 4}},
	{6, {0x08, 0, 0, 3, 4, 5}},
	{6, {0x2B, 0x0D, 2, 3, 4, 5}},
};

static void only_a_pause_ends_a_reply_of_unknown_length(void)
{
	for (size_t i = 0U; i < sizeof(unknown_messages) / sizeof(unknown_messages[0]); i++) {
		uint8_t frame[9];
		size_t length =
			make_frame(frame, 9U, unknown_messages[i].pdu, unknown_messages[i].length);

		CHECK_INT(omnimodbus_rtu_reply_missing(frame, 1U), 4);
		CHECK(omnimodbus_rtu_reply_missing(frame, length) == OMNIMODBUS_RTU_LENGTH_UNKNOWN);
	}
}

static void a_message_of_unknown_length_ends_at_a_pause(void)
{
	const uint8_t request[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	uint8_t bytes[32];
	size_t used;

	for (size_t i = 0U; i < sizeof(unknown_messages) / sizeof(unknown_messages[0]); i++) {
		size_t length = make_frame(bytes, 9U, unknown_messages[i].pdu,
					   unknown_messages[i].length);
		size_t both;

		for (size_t part = 0U; part <= length; part++) {
			CHECK_INT(next(bytes, part, OMNIMODBUS_RTU_ACTIVE, 9U, &used),
				  OMNIMODBUS_PENDING);
			CHECK_INT(used, 0);
		}
		CHECK_INT(next(bytes, 1U, OMNIMODBUS_RTU_PAUSED, 9U, &used),
			  OMNIMODBUS_ERROR_MALFORMED);
		CHECK_INT(next(bytes, length - 1U, OMNIMODBUS_RTU_PAUSED, 9U, &used),
			  OMNIMODBUS_ERROR_CHECKSUM);
		CHECK_INT(next(bytes, length, OMNIMODBUS_RTU_PAUSED, 9U, &used), OMNIMODBUS_OK);
		CHECK_INT(next(bytes, length, OMNIMODBUS_RTU_PAUSED, 17U, &used),
			  OMNIMODBUS_PENDING);
		/* A request right behind it makes both unreadable. */
		both = length + make_frame(&bytes[length], 17U, request, sizeof(request));
		CHECK_INT(next(bytes, both, OMNIMODBUS_RTU_ACTIVE, 17U, &used), OMNIMODBUS_PENDING);
		CHECK_INT(next(bytes, both, OMNIMODBUS_RTU_PAUSED, 17U, &used),
			  OMNIMODBUS_ERROR_CHECKSUM);
	}
}

static void a_message_of_unknown_length_has_at_most_256_bytes(void)
{
	uint8_t pdu[OMNIMODBUS_PDU_MAX] = {0x41};
	uint8_t bytes[OMNIMODBUS_RTU_FRAME_MAX + 1U] = {0};
	size_t used;

	CHECK_INT(make_frame(bytes, 9U, pdu, sizeof(pdu)), 256);
	CHECK_INT(next(bytes, 256U, OMNIMODBUS_RTU_ACTIVE, 9U, &used), OMNIMODBUS_PENDING);
	CHECK_INT(next(bytes, 256U, OMNIMODBUS_RTU_PAUSED, 9U, &used), OMNIMODBUS_OK);
	CHECK_INT(next(bytes, 257U, OMNIMODBUS_RTU_ACTIVE, 9U, &used),
		  OMNIMODBUS_ERROR_FRAME_TOO_LONG);
	CHECK_INT(next(bytes, 257U, OMNIMODBUS_RTU_PAUSED, 9U, &used),
		  OMNIMODBUS_ERROR_FRAME_TOO_LONG);
}

/* A slave as doc/own-connection.md describes it, with the receive buffer of the design. */
struct slave {
	uint8_t unit;
	uint8_t buffer[264];
	size_t length;
	/* After an error: drop everything until the line pauses. */
	bool out_of_step;
	unsigned int errors;
	/* The requests that the slave carried out, and the last of them. */
	unsigned int requests;
	uint8_t request_unit;
	uint8_t request[OMNIMODBUS_PDU_MAX];
	size_t request_length;
};

static void slave_takes_bytes(struct slave *slave, enum omnimodbus_rtu_line line)
{
	struct omnimodbus_rtu_request request;
	size_t used;
	enum omnimodbus_result result = omnimodbus_rtu_next_request(
		slave->buffer, slave->length, line, slave->unit, &used, &request);

	if (result == OMNIMODBUS_OK) {
		slave->requests++;
		slave->request_unit = request.unit;
		slave->request_length = request.pdu_length;
		memcpy(slave->request, request.pdu, request.pdu_length);
	} else if (result != OMNIMODBUS_PENDING) {
		slave->errors++;
		slave->out_of_step = line != OMNIMODBUS_RTU_PAUSED;
	}
	slave->length -= used;
	memmove(slave->buffer, &slave->buffer[used], slave->length);
}

static void slave_receives(struct slave *slave, const uint8_t *data, size_t length)
{
	if (slave->out_of_step) {
		return;
	}
	CHECK(length <= sizeof(slave->buffer) - slave->length);
	memcpy(&slave->buffer[slave->length], data, length);
	slave->length += length;
	slave_takes_bytes(slave, OMNIMODBUS_RTU_ACTIVE);
}

static void line_pauses(struct slave *slave)
{
	if (slave->out_of_step) {
		slave->out_of_step = false;
		return;
	}
	slave_takes_bytes(slave, OMNIMODBUS_RTU_PAUSED);
	CHECK_INT(slave->length, 0);
}

/* 3.5 characters without a byte: the end of a frame, or a piece that the system delays. */
static void line_is_silent(struct slave *slave)
{
	if (!slave->out_of_step) {
		slave_takes_bytes(slave, OMNIMODBUS_RTU_SILENT);
	}
}

/* The bytes in blocks of this size, and then a pause. If delayed, the line looks silent after each
 * block. */
static struct slave slave_after(uint8_t unit, const uint8_t *line, size_t length, size_t block,
				bool delayed)
{
	struct slave slave = {.unit = unit};

	for (size_t start = 0U; start < length; start += block) {
		slave_receives(&slave, &line[start],
			       length - start < block ? length - start : block);
		if (delayed) {
			line_is_silent(&slave);
		}
	}
	line_pauses(&slave);
	return slave;
}

/* The slave must carry out exactly the PDU inside this frame. */
static void check_carried_out(const struct slave *slave, const uint8_t *frame, size_t length)
{
	CHECK_INT(slave->requests, 1);
	CHECK_INT(slave->request_unit, frame[0]);
	CHECK_INT(slave->request_length, length - 3U);
	CHECK_BYTES(slave->request, &frame[1], length - 3U);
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
	for (size_t block = 1U; block <= 2U * length; block++) {
		struct slave slave = slave_after(17U, line, length, (block + 1U) / 2U,
						 block % 2U == 0U);

		check_carried_out(&slave, &line[255], 8U);
		CHECK_INT(slave.errors, 0);
	}
}

/* The first 5 bytes also pass as a reply without registers: byte count 0, and a good CRC. */
static void a_request_that_starts_like_a_reply_is_answered(void)
{
	const uint8_t line[] = {0x03, 0x04, 0x00, 0x83, 0x00, 0x01, 0xC1, 0xC0};

	CHECK_INT(divided_crc(line, 3U), line[3] | (line[4] << 8));
	for (size_t block = 1U; block <= 2U * sizeof(line); block++) {
		struct slave slave = slave_after(3U, line, sizeof(line), (block + 1U) / 2U,
						 block % 2U == 0U);

		check_carried_out(&slave, line, sizeof(line));
	}
}

/* Frames of unit 9 whose data hold a broadcast write with a good CRC. Their first 8 bytes also pass
 * as a frame, so that a reader who takes these goes on with the write. */
static const uint8_t frames_with_a_write_inside[][19] = {
	/* Echo of 13 bytes. */
	{0x09, 0x08, 0x00, 0x00, 0x01, 0x02, 0x61, 0x12, 0x00, 0x06, 0x00, 0x01, 0x00, 0x2A, 0x58,
	 0x04, 0x00, 0x0A, 0xF0},
	/* Seven registers; the first 8 bytes are also a request. */
	{0x09, 0x03, 0x0E, 0x01, 0x00, 0x03, 0x57, 0xAB, 0x00, 0x06, 0x00, 0x01, 0x00, 0x2A, 0x58,
	 0x04, 0x00, 0x0A, 0xF0},
};

static void a_write_inside_another_frame_is_not_carried_out(void)
{
	for (size_t i = 0U; i < 2U; i++) {
		const uint8_t *line = frames_with_a_write_inside[i];

		CHECK_INT(divided_crc(line, 6U), line[6] | (line[7] << 8));
		CHECK_INT(divided_crc(&line[8], 6U), line[14] | (line[15] << 8));
		CHECK_INT(divided_crc(line, 17U), line[17] | (line[18] << 8));
		for (size_t block = 1U; block <= 19U; block++) {
			CHECK_INT(slave_after(17U, line, 19U, block, false).requests, 0);
			CHECK_INT(slave_after(17U, line, 19U, block, true).requests, 0);
		}
		/* Every way to cut it into three pieces. */
		for (size_t first = 0U; first <= 19U; first++) {
			for (size_t second = first; second <= 19U; second++) {
				struct slave slave = {.unit = 17U};

				slave_receives(&slave, line, first);
				line_is_silent(&slave);
				slave_receives(&slave, &line[first], second - first);
				line_is_silent(&slave);
				slave_receives(&slave, &line[second], 19U - second);
				line_pauses(&slave);
				CHECK_INT(slave.requests, 0);
			}
		}
	}
}

/* The design's test for the restart: what a slave cannot read costs only the time to the pause. */
static void a_slave_answers_again_after_a_pause(void)
{
	const uint8_t pdu[] = {0x03, 0x02, 0x10, 0x00, 0x03};
	uint8_t request[8];

	(void)make_frame(request, 17U, pdu, sizeof(pdu));
	/* A request that is cut off after 1 to 7 bytes; a noise byte; damage without a pause. */
	for (size_t cut = 1U; cut < sizeof(request); cut++) {
		struct slave slave = {.unit = 17U};

		slave_receives(&slave, request, cut);
		line_pauses(&slave);
		CHECK_INT(slave.requests, 0);
		CHECK_INT(slave.errors, 1);
		slave_receives(&slave, request, sizeof(request));
		line_pauses(&slave);
		check_carried_out(&slave, request, sizeof(request));
	}
	for (unsigned int noise = 0U; noise <= 0xFFU; noise++) {
		const uint8_t byte = (uint8_t)noise;
		struct slave slave = {.unit = 17U};

		slave_receives(&slave, &byte, 1U);
		line_pauses(&slave);
		slave_receives(&slave, request, sizeof(request));
		line_pauses(&slave);
		check_carried_out(&slave, request, sizeof(request));
	}
}

static void a_slave_drops_everything_from_an_error_to_the_pause(void)
{
	const uint8_t pdu[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	struct slave slave = {.unit = 17U};
	uint8_t request[8];
	uint8_t damaged[8];

	(void)make_frame(request, 17U, pdu, sizeof(pdu));
	memcpy(damaged, request, sizeof(damaged));
	damaged[4] ^= 1U;
	slave_receives(&slave, damaged, sizeof(damaged));
	CHECK_INT(slave.errors, 1);
	slave_receives(&slave, request, sizeof(request));
	line_pauses(&slave);
	CHECK_INT(slave.requests, 0);
	slave_receives(&slave, request, sizeof(request));
	line_pauses(&slave);
	check_carried_out(&slave, request, sizeof(request));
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
	RUN(a_request_counts_only_at_a_pause);
	RUN(a_request_that_can_go_on_waits_longer);
	RUN(the_end_of_every_public_message_is_found);
	RUN(a_master_knows_how_many_bytes_are_missing);
	RUN(a_reply_that_cannot_be_whole_misses_nothing);
	RUN(only_a_pause_ends_a_reply_of_unknown_length);
	RUN(bytes_behind_the_received_ones_have_no_effect);
	RUN(no_bytes_need_no_buffer);
	RUN(the_end_of_every_exception_is_found);
	RUN(a_pause_inside_a_frame_ends_it);
	RUN(damaged_bytes_are_refused_at_the_longest_possible_length);
	RUN(the_list_of_objects_may_fill_the_longest_frame);
	RUN(a_message_of_unknown_length_ends_at_a_pause);
	RUN(a_message_of_unknown_length_has_at_most_256_bytes);
	RUN(a_request_behind_the_reply_of_another_unit_is_found);
	RUN(a_request_that_starts_like_a_reply_is_answered);
	RUN(a_write_inside_another_frame_is_not_carried_out);
	RUN(a_slave_answers_again_after_a_pause);
	RUN(a_slave_drops_everything_from_an_error_to_the_pause);
	return check_result();
}
