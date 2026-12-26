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

static void check_slave(const uint8_t *bytes, size_t size, enum omnimodbus_rtu_line line,
			uint8_t unit)
{
	struct omnimodbus_rtu_request request = {0};
	size_t used = 0U;
	enum omnimodbus_result result =
		omnimodbus_rtu_next_request(bytes, size, line, unit, &used, &request);

	REQUIRE(used <= size);
	if (result == OMNIMODBUS_OK) {
		REQUIRE(line != OMNIMODBUS_RTU_ACTIVE);
		REQUIRE(request.unit == unit || request.unit == OMNIMODBUS_RTU_BROADCAST);
		REQUIRE(request.pdu_length >= 1U && request.pdu_length <= OMNIMODBUS_PDU_MAX);
		REQUIRE(request.pdu > bytes);
		REQUIRE((size_t)(request.pdu - bytes) + request.pdu_length +
				OMNIMODBUS_RTU_CRC_LENGTH <=
			used);
	} else if (result != OMNIMODBUS_PENDING || line == OMNIMODBUS_RTU_PAUSED) {
		REQUIRE(used == size);
	}
}

static void check_master(const uint8_t *bytes, size_t size, uint8_t unit)
{
	const uint8_t *pdu;
	size_t length;

	if (omnimodbus_rtu_reply_check(bytes, size, unit, &pdu, &length) == OMNIMODBUS_OK) {
		REQUIRE(pdu == &bytes[1] && length + 3U == size && bytes[0] == unit);
	} else {
		REQUIRE(pdu == NULL && length == 0U);
	}
	/* A master that receives what is missing never needs more than the longest frame. */
	length = omnimodbus_rtu_reply_missing(bytes, size);
	REQUIRE(length == 0U || length == OMNIMODBUS_RTU_LENGTH_UNKNOWN ||
		size + length <= OMNIMODBUS_RTU_FRAME_MAX);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	uint8_t setup = take_byte(&data, &size);
	uint8_t unit = (uint8_t)(1U + take_byte(&data, &size) % OMNIMODBUS_RTU_UNIT_MAX);
	uint8_t *bytes = exact_copy(data, size);

	if ((setup & 0x80U) != 0U && size > 3U && size <= OMNIMODBUS_RTU_FRAME_MAX) {
		if ((setup & 0x40U) != 0U) {
			bytes[0] = unit;
		}
		(void)omnimodbus_rtu_frame_finish(bytes, size, bytes[0], UINT8_MAX, size - 3U);
	}
	check_slave(bytes, size, (enum omnimodbus_rtu_line)(setup % 3U), unit);
	check_master(bytes, size, unit);
	free(bytes);
	return 0;
}
