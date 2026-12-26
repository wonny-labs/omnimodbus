/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * "MTG" is the "MODBUS Messaging on TCP/IP Implementation Guide V1.0b".
 */
#include "check.h"
#include "guarded.h"
#include <omnimodbus/tcp_frame.h>

/* A request that reads register 43, built as MTG 4.4.1.2 says. */
static const uint8_t request_frame[] = {0x3A, 0x7C, 0x00, 0x00, 0x00, 0x06,
					0xFF, 0x03, 0x00, 0x2A, 0x00, 0x01};

/* The request frame and a shorter frame, of another transaction and unit. */
static const uint8_t two_frames[] = {0x3A, 0x7C, 0x00, 0x00, 0x00, 0x06, 0xFF, 0x03, 0x00, 0x2A,
				     0x00, 0x01, 0x3A, 0x7D, 0x00, 0x00, 0x00, 0x02, 0x09, 0x11};

static struct guarded frame_block;
static struct guarded part_block;

static struct omnimodbus_tcp_frame reply_of(uint16_t transaction, uint8_t unit)
{
	static const uint8_t pdu[] = {0x03, 0x02, 0x00, 0x9C};

	return (struct omnimodbus_tcp_frame){transaction, unit, pdu, sizeof(pdu)};
}

static void a_header_has_the_layout_of_the_guide(void)
{
	uint8_t *frame = guarded_copy(&frame_block, request_frame, sizeof(request_frame));

	memset(frame, 0xEE, OMNIMODBUS_TCP_HEADER_LENGTH);
	CHECK_INT(omnimodbus_tcp_frame_finish(frame, sizeof(request_frame), 0x3A7C, 0xFF, 5U),
		  sizeof(request_frame));
	CHECK_BYTES(frame, request_frame, sizeof(request_frame));
}

static void a_frame_holds_a_pdu_of_1_to_253_bytes(void)
{
	uint8_t *frame = guarded_space(&frame_block, OMNIMODBUS_TCP_FRAME_MAX);

	CHECK_INT(omnimodbus_tcp_frame_finish(frame, OMNIMODBUS_TCP_FRAME_MAX, 1U, 1U, 0U), 0);
	CHECK_INT(omnimodbus_tcp_frame_finish(frame, OMNIMODBUS_TCP_FRAME_MAX, 1U, 1U, 1U), 8);
	CHECK_INT(frame[5], 2);
	CHECK_INT(omnimodbus_tcp_frame_finish(frame, OMNIMODBUS_TCP_FRAME_MAX, 1U, 1U, 253U), 260);
	CHECK_INT(frame[4], 0);
	CHECK_INT(frame[5], 254);
	CHECK_INT(omnimodbus_tcp_frame_finish(frame, 1000U, 1U, 1U, 254U), 0);
	CHECK_INT(omnimodbus_tcp_frame_finish(frame, 1000U, 1U, 1U, SIZE_MAX), 0);
}

static void a_frame_must_fit_into_its_buffer(void)
{
	uint8_t frame[12];

	CHECK_INT(omnimodbus_tcp_frame_finish(frame, 11U, 1U, 1U, 5U), 0);
	CHECK_INT(omnimodbus_tcp_frame_finish(frame, 12U, 1U, 1U, 5U), 12);
	CHECK_INT(omnimodbus_tcp_frame_finish(frame, 0U, 1U, 1U, 5U), 0);
}

/* The frames of two_frames that the decoder has returned so far. */
struct received {
	unsigned int frames;
};

static void check_frame(struct received *received, const struct omnimodbus_tcp_frame *frame)
{
	if (received->frames == 0U) {
		CHECK_INT(frame->transaction, 0x3A7C);
		CHECK_INT(frame->unit, 0xFF);
		CHECK_INT(frame->pdu_length, 5);
		CHECK_BYTES(frame->pdu, &request_frame[7], 5U);
	} else {
		CHECK_INT(frame->transaction, 0x3A7D);
		CHECK_INT(frame->unit, 9);
		CHECK_INT(frame->pdu_length, 1);
		CHECK_INT(frame->pdu[0], 0x11);
	}
	received->frames++;
}

/* Gives the decoder one received part and handles every frame, as a connection does. */
static void receive(struct omnimodbus_tcp_decoder *decoder, struct received *received,
		    const uint8_t *part, size_t length)
{
	const uint8_t *data = guarded_copy(&part_block, part, length);
	const uint8_t *end = data + length;

	while (length > 0U) {
		struct omnimodbus_tcp_frame frame;

		CHECK_INT(omnimodbus_tcp_decode(decoder, &data, &length, &frame), OMNIMODBUS_OK);
		CHECK(data + length == end);
		if (frame.pdu != NULL) {
			check_frame(received, &frame);
		} else {
			CHECK_INT(length, 0);
		}
	}
}

static void two_frames_in_one_buffer_are_both_returned(void)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct received received = {0};

	receive(&decoder, &received, two_frames, sizeof(two_frames));
	CHECK_INT(received.frames, 2);
}

static void every_split_position_gives_the_same_frames(void)
{
	for (size_t first = 0U; first <= sizeof(two_frames); first++) {
		for (size_t second = first; second <= sizeof(two_frames); second++) {
			struct omnimodbus_tcp_decoder decoder = {0};
			struct received received = {0};

			receive(&decoder, &received, two_frames, first);
			receive(&decoder, &received, &two_frames[first], second - first);
			receive(&decoder, &received, &two_frames[second],
				sizeof(two_frames) - second);
			CHECK_INT(received.frames, 2);
		}
	}
}

static void single_bytes_give_the_same_frames(void)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct received received = {0};

	for (size_t i = 0U; i < sizeof(two_frames); i++) {
		CHECK_INT(received.frames, i < sizeof(request_frame) ? 0 : 1);
		receive(&decoder, &received, &two_frames[i], 1U);
	}
	CHECK_INT(received.frames, 2);
}

static void a_truncated_frame_is_never_returned(void)
{
	for (size_t length = 0U; length < sizeof(request_frame); length++) {
		struct omnimodbus_tcp_decoder decoder = {0};
		struct received received = {0};

		receive(&decoder, &received, request_frame, length);
		CHECK_INT(received.frames, 0);
	}
}

static void no_bytes_change_nothing(void)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct omnimodbus_tcp_frame frame = reply_of(0U, 0U);
	const uint8_t *data = NULL;
	size_t length = 0U;

	CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame), OMNIMODBUS_OK);
	CHECK(frame.pdu == NULL);
}

/* The result for a header with these fields; the bytes for the longest frame follow it. */
static enum omnimodbus_result decode_header(uint16_t protocol, uint16_t length_field,
					    size_t *pdu_length)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct omnimodbus_tcp_frame frame;
	uint8_t bytes[300] = {0x3A,
			      0x7C,
			      (uint8_t)(protocol >> 8),
			      (uint8_t)protocol,
			      (uint8_t)(length_field >> 8),
			      (uint8_t)length_field,
			      0xFF};
	const uint8_t *data = bytes;
	size_t length = sizeof(bytes);
	enum omnimodbus_result result = omnimodbus_tcp_decode(&decoder, &data, &length, &frame);

	*pdu_length = frame.pdu_length;
	CHECK((frame.pdu != NULL) == (result == OMNIMODBUS_OK));
	if (result != OMNIMODBUS_OK) {
		size_t left = length;

		CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame), result);
		CHECK(frame.pdu == NULL);
		CHECK_INT(length, left);
	}
	return result;
}

static void the_length_field_is_2_to_254(void)
{
	for (unsigned int field = 0U; field <= 0xFFFFU; field++) {
		size_t pdu_length;
		bool valid = field >= 2U && field <= 254U;

		CHECK_INT(decode_header(0U, (uint16_t)field, &pdu_length),
			  valid ? OMNIMODBUS_OK : OMNIMODBUS_ERROR_LENGTH_FIELD);
		CHECK_INT(pdu_length, valid ? field - 1U : 0U);
	}
}

static void another_protocol_breaks_the_stream(void)
{
	size_t pdu_length;

	CHECK_INT(decode_header(0x0001, 6U, &pdu_length), OMNIMODBUS_ERROR_PROTOCOL_ID);
	CHECK_INT(decode_header(0x0100, 6U, &pdu_length), OMNIMODBUS_ERROR_PROTOCOL_ID);
	CHECK_INT(decode_header(0x0100, 0U, &pdu_length), OMNIMODBUS_ERROR_PROTOCOL_ID);
}

static void a_broken_header_is_found_without_waiting_for_more(void)
{
	const uint8_t header[] = {0x3A, 0x7C, 0x00, 0x00, 0x00, 0xFF};
	struct omnimodbus_tcp_decoder decoder = {0};
	struct omnimodbus_tcp_frame frame;
	const uint8_t *data = header;
	size_t length = sizeof(header);

	CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame),
		  OMNIMODBUS_ERROR_LENGTH_FIELD);
}

static void a_broken_second_header_keeps_the_first_frame(void)
{
	uint8_t bytes[sizeof(two_frames)];
	struct omnimodbus_tcp_decoder decoder = {0};
	struct omnimodbus_tcp_frame frame;
	const uint8_t *data = bytes;
	size_t length = sizeof(bytes);

	memcpy(bytes, two_frames, sizeof(bytes));
	bytes[sizeof(request_frame) + 3U] = 1U;
	CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame), OMNIMODBUS_OK);
	CHECK_INT(frame.pdu_length, 5);
	CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame),
		  OMNIMODBUS_ERROR_PROTOCOL_ID);
	CHECK(frame.pdu == NULL);
}

/* Gives the decoder bytes that must not complete a frame. */
static void decode_part(struct omnimodbus_tcp_decoder *decoder, const uint8_t *part, size_t length)
{
	struct omnimodbus_tcp_frame frame;

	CHECK_INT(omnimodbus_tcp_decode(decoder, &part, &length, &frame), OMNIMODBUS_OK);
	CHECK(frame.pdu == NULL);
}

static void the_decoder_tells_how_many_bytes_are_missing(void)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct received received = {0};

	/* Up to the length field, then the unit and the PDU. */
	CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 6);
	decode_part(&decoder, two_frames, 1U);
	CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 5);
	decode_part(&decoder, &two_frames[1], 4U);
	CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 1);
	decode_part(&decoder, &two_frames[5], 1U);
	CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 6);
	decode_part(&decoder, &two_frames[6], 5U);
	CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 1);
	receive(&decoder, &received, &two_frames[11], 1U);
	CHECK_INT(received.frames, 1);
	/* The next frame, although the buffer still holds this one. */
	CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 6);
	decode_part(&decoder, &two_frames[12], 6U);
	CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 2);
}

static void missing_bytes_never_reach_into_the_next_frame(void)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct received received = {0};
	size_t position = 0U;
	unsigned int calls = 0U;

	while (position < sizeof(two_frames) && calls < 10U) {
		size_t count = omnimodbus_tcp_decoder_missing(&decoder);

		calls++;
		CHECK(count >= 1U && count <= sizeof(two_frames) - position);
		if (count == 0U || count > sizeof(two_frames) - position) {
			return;
		}
		receive(&decoder, &received, &two_frames[position], count);
		position += count;
		/* Each frame ends with the bytes that were asked for. */
		CHECK_INT(received.frames, calls / 2U);
	}
	CHECK_INT(received.frames, 2);
	CHECK_INT(calls, 4);
}

static void the_longest_frame_misses_254_bytes_after_its_length(void)
{
	const uint8_t header[] = {0x3A, 0x7C, 0x00, 0x00, 0x00, 0xFE};
	struct omnimodbus_tcp_decoder decoder = {0};

	decode_part(&decoder, header, sizeof(header));
	CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 254);
}

static void nothing_is_missing_after_a_broken_header(void)
{
	static const uint8_t headers[][6] = {
		{0x3A, 0x7C, 0x00, 0x01, 0x00, 0x06},
		{0x3A, 0x7C, 0x00, 0x00, 0x00, 0x01},
		{0x3A, 0x7C, 0x00, 0x00, 0x00, 0xFF},
		{0x3A, 0x7C, 0x00, 0x00, 0xFF, 0xFF},
	};

	for (size_t i = 0U; i < sizeof(headers) / sizeof(headers[0]); i++) {
		struct omnimodbus_tcp_decoder decoder = {0};
		struct omnimodbus_tcp_frame frame;
		const uint8_t *data = headers[i];
		size_t length = 5U;

		CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame), OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 1);
		length = 1U;
		CHECK(omnimodbus_tcp_decode(&decoder, &data, &length, &frame) != OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder), 0);
	}
}

static void a_reply_must_have_the_transaction_of_the_request(void)
{
	struct omnimodbus_tcp_frame reply = reply_of(0x3A7C, 7U);

	CHECK(omnimodbus_tcp_reply_matches(&reply, 0x3A7C));
	for (unsigned int bit = 0U; bit < 16U; bit++) {
		reply = reply_of((uint16_t)(0x3A7CU ^ (1U << bit)), 7U);
		CHECK(!omnimodbus_tcp_reply_matches(&reply, 0x3A7C));
	}
}

static void a_reply_may_have_any_unit(void)
{
	for (unsigned int unit = 0U; unit <= 255U; unit++) {
		struct omnimodbus_tcp_frame reply = reply_of(0x3A7C, (uint8_t)unit);

		CHECK(omnimodbus_tcp_reply_matches(&reply, 0x3A7C));
	}
}

/* The decoder returns such a frame, with transaction 0, while it waits for more bytes. */
static void a_frame_without_a_pdu_matches_no_request(void)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct omnimodbus_tcp_frame frame;
	const uint8_t *data = request_frame;
	size_t length = sizeof(request_frame) - 1U;

	CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame), OMNIMODBUS_OK);
	CHECK(!omnimodbus_tcp_reply_matches(&frame, 0U));
}

static void the_reply_after_a_late_one_is_still_found(void)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct omnimodbus_tcp_frame frame;
	const uint8_t *data = two_frames;
	size_t length = sizeof(two_frames);

	CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame), OMNIMODBUS_OK);
	CHECK(!omnimodbus_tcp_reply_matches(&frame, 0x3A7D));
	CHECK_INT(omnimodbus_tcp_decode(&decoder, &data, &length, &frame), OMNIMODBUS_OK);
	CHECK(omnimodbus_tcp_reply_matches(&frame, 0x3A7D));
}

int main(void)
{
	RUN(a_header_has_the_layout_of_the_guide);
	RUN(a_frame_holds_a_pdu_of_1_to_253_bytes);
	RUN(a_frame_must_fit_into_its_buffer);
	RUN(two_frames_in_one_buffer_are_both_returned);
	RUN(every_split_position_gives_the_same_frames);
	RUN(single_bytes_give_the_same_frames);
	RUN(a_truncated_frame_is_never_returned);
	RUN(no_bytes_change_nothing);
	RUN(the_length_field_is_2_to_254);
	RUN(another_protocol_breaks_the_stream);
	RUN(a_broken_header_is_found_without_waiting_for_more);
	RUN(a_broken_second_header_keeps_the_first_frame);
	RUN(the_decoder_tells_how_many_bytes_are_missing);
	RUN(missing_bytes_never_reach_into_the_next_frame);
	RUN(the_longest_frame_misses_254_bytes_after_its_length);
	RUN(nothing_is_missing_after_a_broken_header);
	RUN(a_reply_must_have_the_transaction_of_the_request);
	RUN(a_reply_may_have_any_unit);
	RUN(a_frame_without_a_pdu_matches_no_request);
	RUN(the_reply_after_a_late_one_is_still_found);
	return check_result();
}
