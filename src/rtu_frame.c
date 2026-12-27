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
	return function == OMB_WRITE_SINGLE_COIL ||
	       function == OMB_WRITE_SINGLE_REGISTER ||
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
	if (unit == OMB_RTU_BROADCAST &&
	    !is_write_request(frame[OMB_RTU_HEADER_LENGTH])) {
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

/* APS 6.8.1: the data of sub-function 0 has any length, and that of the others 2 bytes. */
static size_t diagnostics_length(const uint8_t *pdu, size_t length)
{
	if (length < 3U) {
		return LENGTH_NEEDS_MORE;
	}
	return pdu[1] == 0U && pdu[2] == 0U ? LENGTH_UNKNOWN : 5U;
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
		return diagnostics_length(pdu, length);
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
	case OMB_WRITE_READ_REGISTERS:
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
	case OMB_WRITE_READ_REGISTERS:
		return counted_length(pdu, length, 1U);
	case OMB_WRITE_SINGLE_COIL:
	case OMB_WRITE_SINGLE_REGISTER:
	case GET_COMM_EVENT_COUNTER:
	case OMB_WRITE_MULTIPLE_COILS:
	case OMB_WRITE_MULTIPLE_REGISTERS:
		return 5U;
	case DIAGNOSTICS:
		return diagnostics_length(pdu, length);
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

size_t omb_rtu_reply_missing(const uint8_t *frame, size_t length)
{
	/* The shortest reply with a known length has a PDU of two bytes. */
	const size_t shortest = FRAME_MIN + 1U;
	size_t pdu_length;
	size_t whole;

	if (length <= OMB_RTU_HEADER_LENGTH) {
		return shortest - length;
	}
	pdu_length = reply_length(&frame[OMB_RTU_HEADER_LENGTH],
				  length - OMB_RTU_HEADER_LENGTH);
	if (pdu_length == LENGTH_UNKNOWN) {
		return OMB_RTU_LENGTH_UNKNOWN;
	}
	if (pdu_length == LENGTH_NEEDS_MORE) {
		/* All bytes so far belong to the PDU, which has at least one more. */
		return 1U + OMB_RTU_CRC_LENGTH;
	}
	whole = OMB_RTU_HEADER_LENGTH + pdu_length + OMB_RTU_CRC_LENGTH;
	return whole <= length || whole > OMB_RTU_FRAME_MAX ? 0U : whole - length;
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
	*pdu = &frame[OMB_RTU_HEADER_LENGTH];
	*pdu_length = length - OMB_RTU_HEADER_LENGTH - OMB_RTU_CRC_LENGTH;
	return OMB_OK;
}

/* Whether the received bytes start with a frame whose PDU has this length: OMB_OK,
 * OMB_PENDING when more bytes decide, or OMB_ERROR_CHECKSUM when they do not. */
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

/* Finds the end of the frame at the front of at least one byte. OMB_PENDING: only without a
 * pause, and never from OMB_RTU_FRAME_MAX + 1 bytes on. */
static enum omb_result find_frame(const uint8_t *data, size_t length, bool paused,
				  size_t *frame_length)
{
	const uint8_t *pdu = &data[OMB_RTU_HEADER_LENGTH];
	size_t lengths[2];
	size_t longest = 0U;
	bool open = false;

	if (length == OMB_RTU_HEADER_LENGTH) {
		return paused ? OMB_ERROR_MALFORMED : OMB_PENDING;
	}
	lengths[0] = request_length(pdu, length - OMB_RTU_HEADER_LENGTH);
	lengths[1] = reply_length(pdu, length - OMB_RTU_HEADER_LENGTH);
	if (lengths[1] == LENGTH_UNKNOWN) {
		if (!paused && length <= OMB_RTU_FRAME_MAX) {
			return OMB_PENDING;
		}
		*frame_length = length;
		return check_frame(data, length);
	}
	for (size_t i = 0U; i < 2U; i++) {
		enum omb_result result = check_front(data, length, lengths[i]);

		if (result == OMB_OK && lengths[i] > longest) {
			longest = lengths[i];
		}
		open = open || result == OMB_PENDING;
	}
	/* A shorter length can pass the CRC too, for some addresses in every request. So it must
	 * not end a frame that may be longer. */
	if (open && !paused) {
		return OMB_PENDING;
	}
	if (longest > 0U) {
		*frame_length = OMB_RTU_HEADER_LENGTH + longest + OMB_RTU_CRC_LENGTH;
		return OMB_OK;
	}
	return open ? OMB_ERROR_MALFORMED : OMB_ERROR_CHECKSUM;
}

/* Whether a good frame is a request that this slave carries out. */
static bool is_request_for(const uint8_t *frame, size_t frame_length, uint8_t unit)
{
	const uint8_t *pdu = &frame[OMB_RTU_HEADER_LENGTH];
	size_t pdu_length = frame_length - OMB_RTU_HEADER_LENGTH - OMB_RTU_CRC_LENGTH;
	size_t expected = request_length(pdu, pdu_length);

	if ((pdu[0] & OMB_EXCEPTION_FLAG) != 0U ||
	    (expected != LENGTH_UNKNOWN && expected != pdu_length)) {
		return false;
	}
	return frame[0] == OMB_RTU_BROADCAST ? is_write_request(pdu[0]) : frame[0] == unit;
}

enum omb_result omb_rtu_next_request(const uint8_t *data, size_t length,
				     enum omb_rtu_line line, uint8_t unit,
				     size_t *used,
				     struct omb_rtu_request *request)
{
	bool paused = line == OMB_RTU_PAUSED;

	*used = 0U;
	*request = (struct omb_rtu_request){0};
	while (*used < length) {
		const uint8_t *frame = &data[*used];
		size_t left = length - *used;
		size_t frame_length = 0U;
		enum omb_result result = find_frame(frame, left, paused, &frame_length);

		if (result == OMB_PENDING) {
			return OMB_PENDING;
		}
		if (result != OMB_OK) {
			*used = length;
			return result;
		}
		if (frame_length == left && is_request_for(frame, frame_length, unit)) {
			if (line == OMB_RTU_ACTIVE) {
				return OMB_PENDING;
			}
			request->unit = frame[0];
			request->pdu = &frame[OMB_RTU_HEADER_LENGTH];
			request->pdu_length = frame_length - OMB_RTU_HEADER_LENGTH -
					      OMB_RTU_CRC_LENGTH;
			*used = length;
			return OMB_OK;
		}
		*used += frame_length;
	}
	return OMB_PENDING;
}
