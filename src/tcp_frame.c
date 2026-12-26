/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modbus frames on TCP; the header states the format and the contract.
 */
#include <omnimodbus/tcp_frame.h>

#include <string.h>

/* The length field counts the bytes after itself, so the first bytes of a frame end with it. */
#define LENGTH_FIELD_END 6U
#define UNIT_LENGTH      1U

static uint16_t get_u16(const uint8_t *from)
{
	return (uint16_t)((from[0] << 8) | from[1]);
}

size_t omnimodbus_tcp_frame_finish(uint8_t *frame, size_t size, uint16_t transaction, uint8_t unit,
				   size_t pdu_length)
{
	size_t length_field;

	if (pdu_length == 0U || pdu_length > OMNIMODBUS_PDU_MAX ||
	    size < OMNIMODBUS_TCP_HEADER_LENGTH + pdu_length) {
		return 0U;
	}
	length_field = UNIT_LENGTH + pdu_length;
	frame[0] = (uint8_t)(transaction >> 8);
	frame[1] = (uint8_t)transaction;
	frame[2] = 0U;
	frame[3] = 0U;
	frame[4] = (uint8_t)(length_field >> 8);
	frame[5] = (uint8_t)length_field;
	frame[6] = unit;
	return OMNIMODBUS_TCP_HEADER_LENGTH + pdu_length;
}

/* Moves bytes into the buffer until it holds target bytes; false when there are not enough. */
static bool collect(struct omnimodbus_tcp_decoder *decoder, size_t target, const uint8_t **data,
		    size_t *length)
{
	size_t missing = target > decoder->length ? target - decoder->length : 0U;
	size_t count = missing < *length ? missing : *length;

	if (count > 0U) {
		memcpy(&decoder->buffer[decoder->length], *data, count);
		decoder->length += count;
		*data += count;
		*length -= count;
	}
	return count == missing;
}

/* The bytes of a frame after its length field, or 0 when the header is broken. The buffer must hold
 * the header up to the length field. */
static size_t bytes_after_length_field(const struct omnimodbus_tcp_decoder *decoder,
				       enum omnimodbus_result *result)
{
	size_t length_field = get_u16(&decoder->buffer[4]);

	if (get_u16(&decoder->buffer[2]) != 0U) {
		*result = OMNIMODBUS_ERROR_PROTOCOL_ID;
		return 0U;
	}
	if (length_field <= UNIT_LENGTH || length_field > UNIT_LENGTH + OMNIMODBUS_PDU_MAX) {
		*result = OMNIMODBUS_ERROR_LENGTH_FIELD;
		return 0U;
	}
	*result = OMNIMODBUS_OK;
	return length_field;
}

enum omnimodbus_result omnimodbus_tcp_decode(struct omnimodbus_tcp_decoder *decoder,
					     const uint8_t **data, size_t *length,
					     struct omnimodbus_tcp_frame *frame)
{
	const uint8_t *buffer = decoder->buffer;
	enum omnimodbus_result result;
	size_t length_field;

	*frame = (struct omnimodbus_tcp_frame){0};
	if (decoder->returned) {
		decoder->returned = false;
		decoder->length = 0U;
	}
	if (!collect(decoder, LENGTH_FIELD_END, data, length)) {
		return OMNIMODBUS_OK;
	}
	/* A broken header stays in the buffer, so each later call ends here again. */
	length_field = bytes_after_length_field(decoder, &result);
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	if (!collect(decoder, LENGTH_FIELD_END + length_field, data, length)) {
		return OMNIMODBUS_OK;
	}
	decoder->returned = true;
	frame->transaction = get_u16(&buffer[0]);
	frame->unit = buffer[6];
	frame->pdu = &buffer[OMNIMODBUS_TCP_HEADER_LENGTH];
	frame->pdu_length = length_field - UNIT_LENGTH;
	return OMNIMODBUS_OK;
}

size_t omnimodbus_tcp_decoder_missing(const struct omnimodbus_tcp_decoder *decoder)
{
	enum omnimodbus_result result;
	size_t rest;

	if (decoder->returned) {
		return LENGTH_FIELD_END;
	}
	if (decoder->length < LENGTH_FIELD_END) {
		return LENGTH_FIELD_END - decoder->length;
	}
	rest = bytes_after_length_field(decoder, &result);
	return result == OMNIMODBUS_OK ? LENGTH_FIELD_END + rest - decoder->length : 0U;
}

bool omnimodbus_tcp_reply_matches(const struct omnimodbus_tcp_frame *reply, uint16_t transaction)
{
	return reply->pdu != NULL && reply->transaction == transaction;
}
