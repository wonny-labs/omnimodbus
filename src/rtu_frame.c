/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modbus frames in RTU mode; the header states the format and the contract.
 */
#include <omnimodbus/rtu_frame.h>

#include <stdbool.h>

/* The shortest frame has a PDU of one byte. */
#define FRAME_MIN (OMB_RTU_HEADER_LENGTH + 1U + OMB_RTU_CRC_LENGTH)

/* MSL 2.5.1.2 and 6.2.2. Without a table: a frame has at most 256 bytes and takes far longer on the
 * line than here. */
static uint16_t crc16(const uint8_t *data, size_t length)
{
	uint32_t crc = 0xFFFFU;

	for (size_t i = 0U; i < length; i++) {
		crc ^= data[i];
		for (unsigned int bit = 0U; bit < 8U; bit++) {
			crc = (crc & 1U) != 0U ? (crc >> 1) ^ 0xA001U : crc >> 1;
		}
	}
	return (uint16_t)crc;
}

static bool is_write_request(uint8_t function)
{
	return function == OMB_WRITE_SINGLE_COIL || function == OMB_WRITE_SINGLE_REGISTER ||
	       function == OMB_WRITE_MULTIPLE_COILS ||
	       function == OMB_WRITE_MULTIPLE_REGISTERS;
}

size_t omb_rtu_frame_finish(uint8_t *frame, size_t size, uint8_t unit, size_t pdu_length)
{
	size_t crc_offset;
	uint16_t crc;

	if (pdu_length == 0U || pdu_length > OMB_PDU_MAX || unit > OMB_RTU_UNIT_MAX ||
	    size < OMB_RTU_HEADER_LENGTH + pdu_length + OMB_RTU_CRC_LENGTH) {
		return 0U;
	}
	if (unit == OMB_RTU_BROADCAST && !is_write_request(frame[OMB_RTU_HEADER_LENGTH])) {
		return 0U;
	}
	frame[0] = unit;
	crc_offset = OMB_RTU_HEADER_LENGTH + pdu_length;
	crc = crc16(frame, crc_offset);
	frame[crc_offset] = (uint8_t)crc;
	frame[crc_offset + 1U] = (uint8_t)(crc >> 8);
	return crc_offset + OMB_RTU_CRC_LENGTH;
}

enum omb_result omb_rtu_reply_check(const uint8_t *frame, size_t length, uint8_t unit,
				    const uint8_t **pdu, size_t *pdu_length)
{
	size_t crc_offset;

	*pdu = NULL;
	*pdu_length = 0U;
	if (length > OMB_RTU_FRAME_MAX) {
		return OMB_ERROR_FRAME_TOO_LONG;
	}
	if (length < FRAME_MIN) {
		return OMB_ERROR_MALFORMED;
	}
	/* The CRC first: until it matches, the unit may be wrong too. */
	crc_offset = length - OMB_RTU_CRC_LENGTH;
	if (crc16(frame, crc_offset) != (frame[crc_offset] | (frame[crc_offset + 1U] << 8))) {
		return OMB_ERROR_CHECKSUM;
	}
	if (unit == OMB_RTU_BROADCAST || frame[0] != unit) {
		return OMB_ERROR_UNIT_MISMATCH;
	}
	*pdu = &frame[OMB_RTU_HEADER_LENGTH];
	*pdu_length = crc_offset - OMB_RTU_HEADER_LENGTH;
	return OMB_OK;
}
