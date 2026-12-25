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

static enum omb_result check(const uint8_t *frame, size_t length, uint8_t unit)
{
	const uint8_t *copy = guarded_copy(&frame_block, frame, length);
	const uint8_t *pdu = frame;
	size_t pdu_length = 99U;
	enum omb_result result = omb_rtu_reply_check(copy, length, unit, &pdu, &pdu_length);

	if (result == OMB_OK) {
		CHECK(pdu == &copy[1]);
		CHECK_INT(pdu_length, length - 3U);
	} else {
		CHECK(pdu == NULL);
		CHECK_INT(pdu_length, 0);
	}
	return result;
}

static void the_crc_matches_an_independent_value(void)
{
	uint8_t *frame = guarded_copy(&frame_block, request_frame, sizeof(request_frame));

	CHECK_INT(divided_crc(request_frame, 2U), 0x8CC6);
	memset(&frame[2], 0, 2U);
	frame[0] = 0U;
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(request_frame), 11U, 1U), 4);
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
		CHECK_INT(omb_rtu_frame_finish(frame, length, 17U, pdu_length), length);
		CHECK_BYTES(frame, expected, length);
	}
}

static void a_frame_holds_a_pdu_of_1_to_253_bytes(void)
{
	uint8_t frame[OMB_RTU_FRAME_MAX + 10U] = {0, 3};

	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 0U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 1U), 4);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 253U), 256);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 254U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, SIZE_MAX), 0);
}

static void a_frame_must_fit_into_its_buffer(void)
{
	uint8_t frame[8] = {0, 3};

	CHECK_INT(omb_rtu_frame_finish(frame, 0U, 1U, 5U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, 7U, 1U, 5U), 0);
	CHECK_INT(omb_rtu_frame_finish(frame, 8U, 1U, 5U), 8);
}

static void reserved_units_are_refused(void)
{
	uint8_t frame[8] = {0, 3};

	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 5U), 8);
	CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 247U, 5U), 8);
	for (unsigned int unit = 248U; unit <= 255U; unit++) {
		CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), (uint8_t)unit, 5U), 0);
	}
}

static void only_a_write_is_broadcast(void)
{
	for (unsigned int code = 0U; code <= 0xFFU; code++) {
		uint8_t frame[8] = {0, (uint8_t)code};
		bool write = code == 5U || code == 6U || code == 15U || code == 16U;

		CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 0U, 5U), write ? 8 : 0);
		CHECK_INT(omb_rtu_frame_finish(frame, sizeof(frame), 1U, 5U), 8);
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

int main(void)
{
	RUN(the_crc_matches_an_independent_value);
	RUN(the_crc_of_every_length_is_right);
	RUN(a_frame_holds_a_pdu_of_1_to_253_bytes);
	RUN(a_frame_must_fit_into_its_buffer);
	RUN(reserved_units_are_refused);
	RUN(only_a_write_is_broadcast);
	RUN(a_broadcast_has_no_reply);
	RUN(only_the_requested_unit_may_reply);
	RUN(every_single_bit_error_is_found);
	RUN(a_truncated_frame_is_refused);
	RUN(a_frame_is_at_most_256_bytes_long);
	return check_result();
}
