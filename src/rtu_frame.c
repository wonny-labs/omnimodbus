/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modbus frames in RTU mode; the header states the format and the contract.
 */
#include <omnimodbus/rtu_frame.h>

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

size_t omb_rtu_frame_finish(uint8_t *frame, size_t size, uint8_t unit, uint8_t unit_max,
			    size_t pdu_length)
{
	size_t crc_offset;
	uint16_t crc;

	if (pdu_length == 0U || pdu_length > OMB_PDU_MAX || unit > unit_max ||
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

/* Whether the bytes are one whole frame with a good CRC. */
static enum omb_result check_frame(const uint8_t *frame, size_t length)
{
	size_t crc_offset;

	if (length > OMB_RTU_FRAME_MAX) {
		return OMB_ERROR_FRAME_TOO_LONG;
	}
	if (length < FRAME_MIN) {
		return OMB_ERROR_MALFORMED;
	}
	crc_offset = length - OMB_RTU_CRC_LENGTH;
	if (crc16(frame, crc_offset) != (frame[crc_offset] | (frame[crc_offset + 1U] << 8))) {
		return OMB_ERROR_CHECKSUM;
	}
	return OMB_OK;
}

/* The functions request_length() and reply_length() give the length that a PDU must have, from its
 * first length bytes, at least 1. They read only what is there and return one of these instead when
 * they cannot tell. */
#define LENGTH_NEEDS_MORE 0U
#define LENGTH_UNKNOWN    SIZE_MAX
/* Longer than a PDU can be. */
#define LENGTH_IMPOSSIBLE (OMB_PDU_MAX + 1U)

#define DIAGNOSTICS_LENGTH 5U

/* Function codes that the library knows only by their length. */
enum {
	READ_EXCEPTION_STATUS = 0x07,
	DIAGNOSTICS = 0x08,
	GET_COMM_EVENT_COUNTER = 0x0B,
	GET_COMM_EVENT_LOG = 0x0C,
	READ_FILE_RECORD = 0x14,
	WRITE_FILE_RECORD = 0x15,
	READ_FIFO_QUEUE = 0x18,
	ENCAPSULATED_INTERFACE = 0x2B,
	/* The type of interface that follows this code. */
	READ_DEVICE_IDENTIFICATION = 0x0E,
};

/* A PDU that ends as many bytes behind its byte count as the count says. */
static size_t counted_length(const uint8_t *pdu, size_t length, size_t count_offset)
{
	return length > count_offset ? count_offset + 1U + pdu[count_offset] : LENGTH_NEEDS_MORE;
}

/* APS 6.21: seven bytes, the last one the number of objects, and then for each object its
 * identifier, its length and its value. */
static size_t identification_length(const uint8_t *pdu, size_t length)
{
	size_t end = 7U;

	if (length < end) {
		return LENGTH_NEEDS_MORE;
	}
	for (unsigned int objects = pdu[6]; objects > 0U; objects--) {
		if (end + 2U > OMB_PDU_MAX) {
			return LENGTH_IMPOSSIBLE;
		}
		if (length < end + 2U) {
			return LENGTH_NEEDS_MORE;
		}
		end += 2U + pdu[end + 1U];
	}
	return end;
}

/* APS 6 */
static size_t request_length(const uint8_t *pdu, size_t length)
{
	switch (pdu[0]) {
	case OMB_READ_COILS:
	case OMB_READ_DISCRETE_INPUTS:
	case OMB_READ_HOLDING_REGISTERS:
	case OMB_READ_INPUT_REGISTERS:
	case OMB_WRITE_SINGLE_COIL:
	case OMB_WRITE_SINGLE_REGISTER:
		return 5U;
	case DIAGNOSTICS:
		return DIAGNOSTICS_LENGTH;
	case READ_EXCEPTION_STATUS:
	case GET_COMM_EVENT_COUNTER:
	case GET_COMM_EVENT_LOG:
	case OMB_REPORT_SERVER_ID:
		return 1U;
	case OMB_WRITE_MULTIPLE_COILS:
	case OMB_WRITE_MULTIPLE_REGISTERS:
		return counted_length(pdu, length, 5U);
	case READ_FILE_RECORD:
	case WRITE_FILE_RECORD:
		return counted_length(pdu, length, 1U);
	case OMB_MASK_WRITE_REGISTER:
		return 7U;
	case OMB_READ_WRITE_REGISTERS:
		return counted_length(pdu, length, 9U);
	case READ_FIFO_QUEUE:
		return 3U;
	case ENCAPSULATED_INTERFACE:
		if (length < 2U) {
			return LENGTH_NEEDS_MORE;
		}
		return pdu[1] == READ_DEVICE_IDENTIFICATION ? 4U : LENGTH_UNKNOWN;
	default:
		return LENGTH_UNKNOWN;
	}
}

/* APS 6, and 7 for an exception */
static size_t reply_length(const uint8_t *pdu, size_t length)
{
	if ((pdu[0] & OMB_EXCEPTION_FLAG) != 0U) {
		return 2U;
	}
	switch (pdu[0]) {
	case OMB_READ_COILS:
	case OMB_READ_DISCRETE_INPUTS:
	case OMB_READ_HOLDING_REGISTERS:
	case OMB_READ_INPUT_REGISTERS:
	case GET_COMM_EVENT_LOG:
	case OMB_REPORT_SERVER_ID:
	case READ_FILE_RECORD:
	case WRITE_FILE_RECORD:
	case OMB_READ_WRITE_REGISTERS:
		return counted_length(pdu, length, 1U);
	case OMB_WRITE_SINGLE_COIL:
	case OMB_WRITE_SINGLE_REGISTER:
	case GET_COMM_EVENT_COUNTER:
	case OMB_WRITE_MULTIPLE_COILS:
	case OMB_WRITE_MULTIPLE_REGISTERS:
		return 5U;
	case DIAGNOSTICS:
		return DIAGNOSTICS_LENGTH;
	case READ_EXCEPTION_STATUS:
		return 2U;
	case OMB_MASK_WRITE_REGISTER:
		return 7U;
	case READ_FIFO_QUEUE:
		/* The only byte count of two bytes. */
		return length < 3U ? LENGTH_NEEDS_MORE : 3U + (((size_t)pdu[1] << 8) | pdu[2]);
	case ENCAPSULATED_INTERFACE:
		if (length < 2U) {
			return LENGTH_NEEDS_MORE;
		}
		return pdu[1] == READ_DEVICE_IDENTIFICATION ? identification_length(pdu, length)
							    : LENGTH_UNKNOWN;
	default:
		return LENGTH_UNKNOWN;
	}
}

/* APS 6.8.1: the data of sub-function 0 has any length. The other sub-functions have 2 bytes. */
static bool is_free_echo(const uint8_t *pdu, size_t length)
{
	return length >= 3U && pdu[0] == DIAGNOSTICS && pdu[1] == 0U && pdu[2] == 0U;
}

/* Whether the received bytes start with a frame whose PDU has this length: OMB_OK, OMB_PENDING when
 * more bytes decide, or OMB_ERROR_CHECKSUM when they do not. */
static enum omb_result check_front(const uint8_t *data, size_t length, size_t pdu_length)
{
	size_t frame_length;

	if (pdu_length == LENGTH_NEEDS_MORE) {
		return OMB_PENDING;
	}
	if (pdu_length > OMB_PDU_MAX) {
		return OMB_ERROR_CHECKSUM;
	}
	frame_length = OMB_RTU_HEADER_LENGTH + pdu_length + OMB_RTU_CRC_LENGTH;
	return frame_length > length ? OMB_PENDING : check_frame(data, frame_length);
}

enum omb_result omb_rtu_next_frame(const uint8_t *data, size_t length, bool paused,
				   size_t *frame_length)
{
	const uint8_t *pdu;
	size_t pdu_bytes;
	enum omb_result result;
	bool more = false;
	size_t lengths[2];

	*frame_length = 0U;
	if (length <= OMB_RTU_HEADER_LENGTH) {
		return paused && length > 0U ? OMB_ERROR_MALFORMED : OMB_PENDING;
	}
	pdu = &data[OMB_RTU_HEADER_LENGTH];
	pdu_bytes = length - OMB_RTU_HEADER_LENGTH;
	lengths[0] = request_length(pdu, pdu_bytes);
	lengths[1] = reply_length(pdu, pdu_bytes);
	/* The shorter one first, so that the result does not depend on how the bytes arrived. */
	if (lengths[0] > lengths[1]) {
		size_t shorter = lengths[1];

		lengths[1] = lengths[0];
		lengths[0] = shorter;
	}
	for (size_t i = 0U; i < 2U; i++) {
		result = check_front(data, length, lengths[i]);
		if (result == OMB_OK) {
			*frame_length =
				OMB_RTU_HEADER_LENGTH + lengths[i] + OMB_RTU_CRC_LENGTH;
			return OMB_OK;
		}
		more = more || result == OMB_PENDING;
	}
	if (lengths[0] == LENGTH_UNKNOWN || is_free_echo(pdu, pdu_bytes)) {
		if (!paused && length <= OMB_RTU_FRAME_MAX) {
			return OMB_PENDING;
		}
		result = check_frame(data, length);
		*frame_length = result == OMB_OK ? length : 0U;
		return result;
	}
	if (!more) {
		return OMB_ERROR_CHECKSUM;
	}
	return paused ? OMB_ERROR_MALFORMED : OMB_PENDING;
}

static void get_pdu(const uint8_t *frame, size_t length, const uint8_t **pdu, size_t *pdu_length)
{
	*pdu = &frame[OMB_RTU_HEADER_LENGTH];
	*pdu_length = length - OMB_RTU_HEADER_LENGTH - OMB_RTU_CRC_LENGTH;
}

enum omb_result omb_rtu_reply_check(const uint8_t *frame, size_t length, uint8_t unit,
				    const uint8_t **pdu, size_t *pdu_length)
{
	/* The CRC first: until it matches, the unit may be wrong too. */
	enum omb_result result = check_frame(frame, length);

	*pdu = NULL;
	*pdu_length = 0U;
	if (result != OMB_OK) {
		return result;
	}
	if (unit == OMB_RTU_BROADCAST || frame[0] != unit) {
		return OMB_ERROR_UNIT_MISMATCH;
	}
	get_pdu(frame, length, pdu, pdu_length);
	return OMB_OK;
}

enum omb_result omb_rtu_request_check(const uint8_t *frame, size_t length, uint8_t unit,
				      const uint8_t **pdu, size_t *pdu_length)
{
	enum omb_result result = check_frame(frame, length);
	bool for_this_unit;

	*pdu = NULL;
	*pdu_length = 0U;
	if (result != OMB_OK) {
		return result;
	}
	for_this_unit = frame[0] == OMB_RTU_BROADCAST
				? is_write_request(frame[OMB_RTU_HEADER_LENGTH])
				: frame[0] == unit;
	if (!for_this_unit) {
		return OMB_ERROR_UNIT_MISMATCH;
	}
	get_pdu(frame, length, pdu, pdu_length);
	return OMB_OK;
}
