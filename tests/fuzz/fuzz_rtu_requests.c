/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A row of frames on a serial line, as a slave and as a master see them. Input: the unit, the
 * silence, and the received bytes. A random checksum is almost never right, so the first byte also
 * says whether the last two bytes become the checksum of the ones before.
 */
#include "fuzz.h"
#include <omnimodbus/rtu_frame.h>

static void check_slave(const uint8_t *bytes, size_t size, enum omb_rtu_line line,
			uint8_t unit)
{
	struct omb_rtu_request request = {0};
	size_t used = 0U;
	enum omb_result result =
		omb_rtu_next_request(bytes, size, line, unit, &used, &request);

	REQUIRE(used <= size);
	if (result == OMB_OK) {
		REQUIRE(line != OMB_RTU_ACTIVE);
		REQUIRE(request.unit == unit || request.unit == OMB_RTU_BROADCAST);
		REQUIRE(request.pdu_length >= 1U && request.pdu_length <= OMB_PDU_MAX);
		REQUIRE(request.pdu > bytes);
		REQUIRE((size_t)(request.pdu - bytes) + request.pdu_length +
				OMB_RTU_CRC_LENGTH <=
			used);
	} else if (result != OMB_PENDING || line == OMB_RTU_PAUSED) {
		REQUIRE(used == size);
	}
}

static void check_master(const uint8_t *bytes, size_t size, uint8_t unit)
{
	const uint8_t *pdu;
	size_t length;

	if (omb_rtu_reply_check(bytes, size, unit, &pdu, &length) == OMB_OK) {
		REQUIRE(pdu == &bytes[1] && length + 3U == size && bytes[0] == unit);
	} else {
		REQUIRE(pdu == NULL && length == 0U);
	}
	/* A master that receives what is missing never needs more than the longest frame. */
	length = omb_rtu_reply_missing(bytes, size);
	REQUIRE(length == 0U || length == OMB_RTU_LENGTH_UNKNOWN ||
		size + length <= OMB_RTU_FRAME_MAX);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	uint8_t setup = take_byte(&data, &size);
	uint8_t unit = (uint8_t)(1U + take_byte(&data, &size) % OMB_RTU_UNIT_MAX);
	uint8_t *bytes = exact_copy(data, size);

	if ((setup & 0x80U) != 0U && size > 3U && size <= OMB_RTU_FRAME_MAX) {
		if ((setup & 0x40U) != 0U) {
			bytes[0] = unit;
		}
		(void)omb_rtu_frame_finish(bytes, size, bytes[0], UINT8_MAX, size - 3U);
	}
	check_slave(bytes, size, (enum omb_rtu_line)(setup % 3U), unit);
	check_master(bytes, size, unit);
	free(bytes);
	return 0;
}
