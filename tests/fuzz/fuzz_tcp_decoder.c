/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The frames on a TCP connection must not depend on how the bytes are divided.
 * Input: the size of the pieces, then the bytes of the connection.
 */
#include "fuzz.h"
#include <omnimodbus/tcp_frame.h>

/* Decodes the next frame from pieces of at most piece bytes, or of just the missing ones. */
static enum omnimodbus_result decode(struct omnimodbus_tcp_decoder *decoder, const uint8_t **data,
				     size_t *size, size_t piece, struct omnimodbus_tcp_frame *frame)
{
	enum omnimodbus_result result;

	do {
		size_t missing = omnimodbus_tcp_decoder_missing(decoder);
		size_t length = piece == 0U ? missing : piece;
		size_t given;

		REQUIRE(missing > 0U && missing <= OMNIMODBUS_TCP_FRAME_MAX);
		length = length < *size ? length : *size;
		given = length;
		*size -= length;
		result = omnimodbus_tcp_decode(decoder, data, &length, frame);
		*size += length;
		REQUIRE(length <= given);
		/* Without a whole frame, no byte is left over. */
		REQUIRE(result != OMNIMODBUS_OK || frame->pdu != NULL || length == 0U);
		REQUIRE(given > missing || length == 0U || result != OMNIMODBUS_OK);
	} while (result == OMNIMODBUS_OK && frame->pdu == NULL && *size > 0U);
	return result;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct omnimodbus_tcp_decoder decoders[2] = {{{0}, 0, false}, {{0}, 0, false}};
	size_t piece = take_byte(&data, &size);
	uint8_t *copy = exact_copy(data, size);
	const uint8_t *rest[2] = {copy, copy};
	size_t sizes[2] = {size, size};
	enum omnimodbus_result result = OMNIMODBUS_OK;

	while (result == OMNIMODBUS_OK && sizes[0] > 0U) {
		struct omnimodbus_tcp_frame frames[2];

		result = decode(&decoders[0], &rest[0], &sizes[0], piece, &frames[0]);
		REQUIRE(decode(&decoders[1], &rest[1], &sizes[1], 0U, &frames[1]) == result);
		REQUIRE((frames[0].pdu == NULL) == (frames[1].pdu == NULL));
		if (result != OMNIMODBUS_OK) {
			REQUIRE(omnimodbus_tcp_decoder_missing(&decoders[0]) == 0U);
		} else if (frames[0].pdu != NULL) {
			REQUIRE(frames[0].pdu_length >= 1U &&
				frames[0].pdu_length <= OMNIMODBUS_PDU_MAX);
			REQUIRE(frames[0].pdu_length == frames[1].pdu_length);
			REQUIRE(memcmp(frames[0].pdu, frames[1].pdu, frames[0].pdu_length) == 0);
			REQUIRE(sizes[0] == sizes[1]);
		}
	}
	free(copy);
	return 0;
}
