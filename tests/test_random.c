/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Random input for the code that reads bytes from the network, always the same for the same seed.
 * Each result is compared with a second, simpler reading of the rules. Useful mainly with
 * AddressSanitizer, because the data ends where the memory block ends.
 */
#include "check.h"
#include "fake_server.h"
#include "guarded.h"
#include <omnimodbus/pdu.h>
#include <omnimodbus/tcp_frame.h>

#define INPUTS 1000000UL

static struct fake_server server;
static struct guarded request_block;
static struct guarded reply_block;
static uint64_t random_state;

/* xorshift64: the C library's rand() differs between systems. */
static uint32_t random_below(uint32_t limit)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 7;
	random_state ^= random_state << 17;
	return (uint32_t)(random_state >> 32) % limit;
}

static bool one_in(uint32_t count)
{
	return random_below(count) == 0U;
}

static void random_bytes(uint8_t *bytes, size_t length)
{
	for (size_t i = 0U; i < length; i++) {
		bytes[i] = (uint8_t)random_below(256U);
	}
}

/* After the first failed check, the loops stop and this shows the input that failed. */
static void print_failed_input(unsigned long input, const char *name, const uint8_t *bytes,
			       size_t length)
{
	if (check_failures == 0) {
		return;
	}
	printf("  input %lu, %s, %zu bytes:", input, name, length);
	for (size_t i = 0U; i < length; i++) {
		printf(" %02X", (unsigned int)bytes[i]);
	}
	printf("\n");
}

static unsigned int field(const uint8_t *bytes)
{
	return bytes[0] * 256U + bytes[1];
}

static void set_field(uint8_t *bytes, unsigned int value)
{
	bytes[0] = (uint8_t)(value / 256U);
	bytes[1] = (uint8_t)(value % 256U);
}

/* The largest quantity of a function code, 0 for a code without a quantity. */
static unsigned int max_quantity(uint8_t function)
{
	switch (function) {
	case 1:
	case 2:
		return 2000U;
	case 3:
	case 4:
	case 23:
		return 125U;
	case 15:
		return 1968U;
	case 16:
		return 123U;
	default:
		return 0U;
	}
}

/* The exception code that a request must get, 0 for none: APS 6 without its state diagrams. */
static unsigned int expected_exception(const uint8_t *request, size_t length)
{
	uint8_t function = request[0];
	unsigned int max = max_quantity(function);
	unsigned int quantity;
	size_t values = 0U;

	if (max == 0U) {
		switch (function) {
		case 5:
			return length == 5U && (field(&request[3]) == 0U ||
						field(&request[3]) == 0xFF00U)
				       ? 0U
				       : 3U;
		case 6:
			return length == 5U ? 0U : 3U;
		case 17:
			return length == 1U ? 0U : 3U;
		case 22:
			return length == 7U ? 0U : 3U;
		default:
			return 1U;
		}
	}
	if (length < 5U) {
		return 3U;
	}
	quantity = field(&request[3]);
	if (quantity == 0U || quantity > max) {
		return 3U;
	}
	if (function == 23U) {
		unsigned int write_quantity;

		if (length < 10U) {
			return 3U;
		}
		write_quantity = field(&request[7]);
		if (write_quantity == 0U || write_quantity > 121U ||
		    request[9] != 2U * write_quantity || length != 10U + 2U * write_quantity) {
			return 3U;
		}
		if (field(&request[5]) + write_quantity > 65536U) {
			return 2U;
		}
	} else if (function >= 15U) {
		values = function == 15U ? (quantity + 7U) / 8U : 2U * quantity;
		if (length != 6U + values || request[5] != values) {
			return 3U;
		}
	} else if (length != 5U) {
		return 3U;
	}
	return field(&request[1]) + quantity > 65536U ? 2U : 0U;
}

/* Random bytes, most of them turned towards a valid request, so that every check is reached. */
static size_t random_request(uint8_t *request)
{
	static const uint8_t functions[] = {1, 2, 3, 4, 5, 6, 15, 16, 17, 22, 23};
	static const size_t lengths[] = {5, 5, 5, 5, 5, 5, 6, 6, 1, 7, 10};
	size_t length = random_below(OMNIMODBUS_PDU_MAX + 1U);
	uint32_t choice = random_below(sizeof(functions));
	unsigned int max;

	random_bytes(request, length > 12U ? 12U : length);
	if (length < 12U || one_in(16U)) {
		return length;
	}
	request[0] = functions[choice];
	length = lengths[choice];
	max = max_quantity(request[0]);
	if (max > 0U) {
		/* Also 0 and one more than the largest. */
		set_field(&request[3], random_below(max + 2U));
		if (one_in(8U)) {
			set_field(&request[1], 65536U - 1U - random_below(max));
		}
	}
	if (request[0] == 5U && !one_in(8U)) {
		set_field(&request[3], one_in(2U) ? 0xFF00U : 0U);
	}
	if (request[0] == 15U || request[0] == 16U) {
		size_t values = request[0] == 15U ? (field(&request[3]) + 7U) / 8U
						  : 2U * field(&request[3]);

		request[5] = (uint8_t)values;
		length += values;
	}
	if (request[0] == 23U) {
		unsigned int write_quantity = random_below(123U);

		set_field(&request[7], write_quantity);
		request[9] = (uint8_t)(2U * write_quantity);
		length += 2U * write_quantity;
		if (one_in(8U)) {
			set_field(&request[5], 65536U - 1U - random_below(121U));
		}
	}
	if (one_in(16U)) {
		length = random_below((uint32_t)length + 2U);
	}
	return length > OMNIMODBUS_PDU_MAX ? OMNIMODBUS_PDU_MAX : length;
}

static void the_server_answers_random_requests_by_the_rules(void)
{
	static const uint8_t id[] = {0x01, 0xFF};
	const struct omnimodbus_access access = {.context = &server, .unit = 1U};
	uint8_t request[OMNIMODBUS_PDU_MAX] = {0};
	unsigned long results[5] = {0};

	server.server_id = id;
	server.server_id_length = sizeof(id);
	for (unsigned long i = 0U; i < INPUTS && check_failures == 0; i++) {
		size_t length = random_request(request);
		const uint8_t *copy = guarded_copy(&request_block, request, length);
		uint8_t *reply = guarded_space(&reply_block, OMNIMODBUS_PDU_MAX);
		unsigned int calls = server.reads + server.writes;
		size_t reply_length = omnimodbus_server_reply(&fake_callbacks, &access, copy,
							      length, reply, OMNIMODBUS_PDU_MAX);
		const uint8_t *data;
		unsigned int exception;

		if (length == 0U) {
			CHECK_INT(reply_length, 0);
			print_failed_input(i, "request", request, length);
			continue;
		}
		exception = expected_exception(request, length);
		results[exception]++;
		if (exception != 0U) {
			CHECK_INT(reply_length, 2);
			CHECK_INT(reply[0], request[0] | 0x80);
			CHECK_INT(reply[1], exception);
			CHECK_INT(server.reads + server.writes, calls);
		} else {
			/* The client must accept every reply of the server. */
			CHECK(reply_length <= OMNIMODBUS_PDU_MAX);
			CHECK_INT(omnimodbus_reply_check(copy, length, reply, reply_length, &data),
				  OMNIMODBUS_OK);
		}
		print_failed_input(i, "request", request, length);
		print_failed_input(i, "reply", reply,
				   reply_length <= OMNIMODBUS_PDU_MAX ? reply_length
								      : OMNIMODBUS_PDU_MAX);
	}
	printf("  replies: %lu normal, %lu exception 1, %lu exception 2, %lu exception 3\n",
	       results[0], results[1], results[2], results[3]);
	CHECK(results[0] > INPUTS / 10U && results[1] > 1000U && results[2] > 1000U &&
	      results[3] > 1000U);
}

static size_t random_client_request(uint8_t *request)
{
	static const uint8_t functions[] = {1, 2, 3, 4, 5, 6, 15, 16, 17, 22, 23};
	static uint16_t values[OMNIMODBUS_WRITE_REGISTERS_MAX];
	uint8_t function = functions[random_below(sizeof(functions))];
	unsigned int max = max_quantity(function);
	uint16_t quantity = (uint16_t)(max == 0U ? 1U : 1U + random_below(max));
	uint16_t address = (uint16_t)random_below(65537U - quantity);

	if (function <= 4U) {
		return omnimodbus_request_read(request, OMNIMODBUS_PDU_MAX, function, address,
					       quantity);
	}
	values[0] = (uint16_t)random_below(65536U);
	if (function == 17U) {
		return omnimodbus_request_report_server_id(request, OMNIMODBUS_PDU_MAX);
	}
	if (function == 22U) {
		return omnimodbus_request_mask_write_register(request, OMNIMODBUS_PDU_MAX, address,
							      values[0],
							      (uint16_t)random_below(65536U));
	}
	if (function == 23U) {
		return omnimodbus_request_write_read_registers(
			request, OMNIMODBUS_PDU_MAX, (uint16_t)random_below(65536U - 121U),
			(uint16_t)(1U + random_below(121U)), values, address, quantity);
	}
	if (function == 5U || function == 15U) {
		return omnimodbus_request_write_coils(request, OMNIMODBUS_PDU_MAX, function,
						      address, quantity, (const uint8_t *)values);
	}
	return omnimodbus_request_write_registers(request, OMNIMODBUS_PDU_MAX, function, address,
						  quantity, values);
}

/* Whether the good reply to a request starts with a byte count. */
static bool replies_with_values(uint8_t function)
{
	return function <= 4U || function == 17U || function == 23U;
}

/* The result for a reply, from the reply that the request asks for. */
static unsigned int expected_result(const uint8_t *request, const uint8_t *reply, size_t length)
{
	uint8_t function = request[0];
	size_t echoed = function == 22U ? 7U : 5U;
	size_t bytes;

	if (length == 0U) {
		return OMNIMODBUS_ERROR_MALFORMED;
	}
	if (reply[0] == function + 128U) {
		return length == 2U && reply[1] >= 1U
			       ? reply[1]
			       : OMNIMODBUS_ERROR_MALFORMED;
	}
	if (reply[0] != function) {
		return OMNIMODBUS_ERROR_FUNCTION_MISMATCH;
	}
	if (function == 17U) {
		return length >= 3U && length == 2U + reply[1] ? OMNIMODBUS_OK
							       : OMNIMODBUS_ERROR_MALFORMED;
	}
	if (replies_with_values(function)) {
		bytes = function <= 2U ? (field(&request[3]) + 7U) / 8U : 2U * field(&request[3]);
		return length == bytes + 2U && reply[1] == bytes ? OMNIMODBUS_OK
								 : OMNIMODBUS_ERROR_MALFORMED;
	}
	if (length != echoed) {
		return OMNIMODBUS_ERROR_MALFORMED;
	}
	for (size_t i = 0U; i < echoed; i++) {
		if (reply[i] != request[i]) {
			return OMNIMODBUS_ERROR_MALFORMED;
		}
	}
	return OMNIMODBUS_OK;
}

static size_t random_reply(uint8_t *reply, const uint8_t *request)
{
	size_t length = random_below(OMNIMODBUS_PDU_MAX + 1U);

	random_bytes(reply, length > 8U ? 8U : length);
	if (length < 8U || one_in(16U)) {
		return length;
	}
	if (one_in(4U)) {
		reply[0] = request[0] | 0x80U;
		reply[1] = (uint8_t)(one_in(8U) ? 0U : random_below(256U));
		length = 2U;
	} else if (request[0] == 17U) {
		reply[0] = request[0];
		reply[1] = (uint8_t)random_below(252U);
		length = 2U + (size_t)reply[1];
	} else if (replies_with_values(request[0])) {
		unsigned int quantity = field(&request[3]);

		reply[0] = request[0];
		reply[1] = (uint8_t)(request[0] <= 2U ? (quantity + 7U) / 8U : 2U * quantity);
		length = 2U + (size_t)reply[1];
	} else {
		length = request[0] == 22U ? 7U : 5U;
		memcpy(reply, request, length);
	}
	if (one_in(4U)) {
		reply[random_below(5U)] ^= (uint8_t)(1U << random_below(8U));
	}
	if (one_in(8U)) {
		length = random_below((uint32_t)length + 2U);
	}
	return length;
}

static void random_replies_are_checked_by_the_rules(void)
{
	uint8_t request[OMNIMODBUS_PDU_MAX];
	uint8_t reply[OMNIMODBUS_PDU_MAX + 2U] = {0};
	unsigned long accepted = 0U;

	for (unsigned long i = 0U; i < INPUTS && check_failures == 0; i++) {
		size_t request_length = random_client_request(request);
		size_t length = random_reply(reply, request);
		const uint8_t *copy = guarded_copy(&reply_block, reply, length);
		const uint8_t *data = reply;
		enum omnimodbus_result result = omnimodbus_reply_check(
			guarded_copy(&request_block, request, request_length), request_length, copy,
			length, &data);

		CHECK(request_length > 0U);
		CHECK_INT(result, expected_result(request, reply, length));
		CHECK(data == (result == OMNIMODBUS_OK && replies_with_values(request[0]) ? &copy[2]
											  : NULL));
		accepted += result == OMNIMODBUS_OK ? 1U : 0U;
		print_failed_input(i, "request", request, request_length);
		print_failed_input(i, "reply", reply, length);
	}
	printf("  replies: %lu accepted\n", accepted);
	CHECK(accepted > INPUTS / 10U && accepted < INPUTS);
}

#define STREAM_MAX 700U

/* Mostly frames with a right header, one after the other, and sometimes a wrong byte. */
static size_t random_stream(uint8_t *stream)
{
	size_t length = 0U;
	unsigned int frames = random_below(5U);

	random_bytes(stream, 8U);
	for (unsigned int i = 0U; i < frames; i++) {
		size_t pdu_length = one_in(4U) ? 1U + random_below(OMNIMODBUS_PDU_MAX)
					       : 1U + random_below(12U);

		if (length + 7U + pdu_length > STREAM_MAX) {
			break;
		}
		random_bytes(&stream[length], 8U);
		set_field(&stream[length + 2U], 0U);
		set_field(&stream[length + 4U], (unsigned int)pdu_length + 1U);
		length += 7U + pdu_length;
	}
	if (length > 0U && one_in(4U)) {
		stream[random_below((uint32_t)length)] ^= (uint8_t)(1U << random_below(8U));
	}
	if (length > 0U && one_in(4U)) {
		length = random_below((uint32_t)length + 1U);
	}
	return length > 0U ? length : random_below(9U);
}

static void random_streams_give_the_frames_they_hold(void)
{
	uint8_t stream[STREAM_MAX] = {0};
	unsigned long frames = 0U;
	unsigned long broken = 0U;

	for (unsigned long i = 0U; i < INPUTS && check_failures == 0; i++) {
		struct omnimodbus_tcp_decoder decoder = {0};
		size_t length = random_stream(stream);
		size_t received = 0U;
		/* The start of the frame that the decoder must return next. */
		size_t start = 0U;
		enum omnimodbus_result result = OMNIMODBUS_OK;

		while (received < length && result == OMNIMODBUS_OK && check_failures == 0) {
			size_t part = 1U + random_below((uint32_t)(length - received));
			const uint8_t *data = guarded_copy(&request_block, &stream[received], part);

			received += part;
			while (part > 0U && result == OMNIMODBUS_OK && check_failures == 0) {
				struct omnimodbus_tcp_frame frame;
				const uint8_t *header = &stream[start];
				size_t before = part;

				result = omnimodbus_tcp_decode(&decoder, &data, &part, &frame);
				if (result != OMNIMODBUS_OK) {
					CHECK(received - start >= 6U);
					CHECK_INT(result, field(&header[2]) != 0U
								  ? OMNIMODBUS_ERROR_PROTOCOL_ID
								  : OMNIMODBUS_ERROR_LENGTH_FIELD);
					CHECK(field(&header[2]) != 0U || field(&header[4]) < 2U ||
					      field(&header[4]) > 254U);
					CHECK(frame.pdu == NULL);
					broken++;
				} else if (frame.pdu != NULL) {
					CHECK(part < before);
					CHECK_INT(field(&header[2]), 0);
					CHECK_INT(frame.pdu_length + 1U, field(&header[4]));
					CHECK(start + 7U + frame.pdu_length == received - part);
					CHECK_INT(frame.transaction, field(header));
					CHECK_INT(frame.unit, header[6]);
					CHECK_BYTES(frame.pdu, &header[7], frame.pdu_length);
					start += 7U + frame.pdu_length;
					frames++;
				} else {
					size_t held = received - start;

					CHECK_INT(part, 0);
					CHECK_INT(omnimodbus_tcp_decoder_missing(&decoder),
						  held < 6U ? 6U - held
							    : 6U + field(&header[4]) - held);
				}
			}
		}
		/* What is left holds neither a complete frame nor a complete broken header. */
		if (result == OMNIMODBUS_OK && length - start >= 6U) {
			CHECK_INT(field(&stream[start + 2U]), 0);
			CHECK(field(&stream[start + 4U]) >= 2U &&
			      field(&stream[start + 4U]) <= 254U);
			CHECK(length - start < 6U + field(&stream[start + 4U]));
		}
		print_failed_input(i, "stream", stream, length);
		print_failed_input(i, "stream received before the failure", stream, received);
	}
	printf("  streams: %lu frames, %lu broken headers\n", frames, broken);
	CHECK(frames > INPUTS && broken > 1000U);
}

int main(void)
{
	random_state = 0x2545F4914F6CDD1DULL;
	RUN(the_server_answers_random_requests_by_the_rules);
	RUN(random_replies_are_checked_by_the_rules);
	RUN(random_streams_give_the_frames_they_hold);
	return check_result();
}
