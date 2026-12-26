/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Random input for the code that reads bytes from the serial line, always the same for the same
 * seed. Each result is compared with a second, simpler reading of the rules. Useful mainly with
 * AddressSanitizer, because the data ends where the memory block ends.
 */
#include "check.h"
#include "guarded.h"
#include <omnimodbus/rtu_frame.h>

#define INPUTS          1000000UL
#define RECEIVED_MAX    300U
#define PDU_MAX         253U
#define UNIT_MAX        247U
/* Unit, PDU and CRC. */
#define FRAME_SIZE(pdu) ((pdu) + 3U)

static struct guarded frame_block;
static uint64_t random_state;

/* xorshift64, as in test_random.c. */
static uint32_t random_below(uint32_t limit)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 7;
	random_state ^= random_state << 17;
	return (uint32_t)(random_state >> 32) % limit;
}

static void random_bytes(uint8_t *bytes, size_t length)
{
	for (size_t i = 0U; i < length; i++) {
		bytes[i] = (uint8_t)random_below(256U);
	}
}

/* The CRC as the two bytes on the line. It shifts to the left and turns the bits round at the end;
 * the module shifts to the right, so that both cannot share a mistake. */
static void second_crc(const uint8_t *data, size_t length, uint8_t crc[2])
{
	unsigned int remainder = 0xFFFFU;

	for (size_t i = 0U; i < 8U * length; i++) {
		unsigned int bit = (data[i / 8U] >> (i % 8U)) & 1U;
		unsigned int top = remainder >> 15;

		remainder = (remainder << 1) & 0xFFFFU;
		if (top != bit) {
			/* x^16 + x^15 + x^2 + 1 */
			remainder ^= 0x8005U;
		}
	}
	crc[0] = 0U;
	crc[1] = 0U;
	for (unsigned int i = 0U; i < 16U; i++) {
		crc[i / 8U] |= (uint8_t)(((remainder >> (15U - i)) & 1U) << (i % 8U));
	}
}

static enum omnimodbus_result expected_result(const uint8_t *frame, size_t length, uint8_t unit)
{
	uint8_t crc[2];

	if (length > 256U) {
		return OMNIMODBUS_ERROR_FRAME_TOO_LONG;
	}
	if (length < 4U) {
		return OMNIMODBUS_ERROR_MALFORMED;
	}
	second_crc(frame, length - 2U, crc);
	if (frame[length - 2U] != crc[0] || frame[length - 1U] != crc[1]) {
		return OMNIMODBUS_ERROR_CHECKSUM;
	}
	return unit != 0U && frame[0] == unit ? OMNIMODBUS_OK : OMNIMODBUS_ERROR_UNIT_MISMATCH;
}

/* Half of the inputs are random bytes, the others a valid frame with 0 to 3 flipped bits. */
static size_t random_frame(uint8_t *frame)
{
	size_t length = random_below(RECEIVED_MAX + 1U);

	if (random_below(2U) == 0U) {
		random_bytes(frame, length);
		return length;
	}
	length = FRAME_SIZE(1U + random_below(PDU_MAX));
	random_bytes(frame, length - 2U);
	second_crc(frame, length - 2U, &frame[length - 2U]);
	for (uint32_t flips = random_below(4U); flips > 0U; flips--) {
		frame[random_below((uint32_t)length)] ^= (uint8_t)(1U << random_below(8U));
	}
	return length;
}

/* The unit of the request: mostly the one in the frame, also a broadcast or any other. */
static uint8_t random_unit(const uint8_t *frame)
{
	uint32_t choice = random_below(8U);

	if (choice == 0U) {
		return OMNIMODBUS_RTU_BROADCAST;
	}
	return choice == 1U ? (uint8_t)random_below(256U) : frame[0];
}

static void random_frames_agree_with_a_second_reading(void)
{
	uint8_t frame[RECEIVED_MAX] = {0};
	unsigned long accepted = 0U;
	unsigned long other_units = 0U;
	unsigned long crc_errors = 0U;

	for (unsigned long i = 0U; i < INPUTS && check_failures == 0; i++) {
		size_t length = random_frame(frame);
		uint8_t unit = random_unit(frame);
		const uint8_t *copy = guarded_copy(&frame_block, frame, length);
		const uint8_t *pdu = frame;
		size_t pdu_length = 999U;
		enum omnimodbus_result result =
			omnimodbus_rtu_reply_check(copy, length, unit, &pdu, &pdu_length);

		CHECK_INT(result, expected_result(frame, length, unit));
		CHECK(pdu == (result == OMNIMODBUS_OK ? &copy[1] : NULL));
		CHECK_INT(pdu_length, result == OMNIMODBUS_OK ? length - 3U : 0U);
		accepted += result == OMNIMODBUS_OK ? 1U : 0U;
		other_units += result == OMNIMODBUS_ERROR_UNIT_MISMATCH ? 1U : 0U;
		crc_errors += result == OMNIMODBUS_ERROR_CHECKSUM ? 1U : 0U;
		if (check_failures > 0) {
			printf("  input %lu, unit %u, %zu bytes:", i, (unsigned int)unit, length);
			for (size_t j = 0U; j < length; j++) {
				printf(" %02X", (unsigned int)frame[j]);
			}
			printf("\n");
		}
	}
	printf("  frames: %lu accepted, %lu other unit, %lu CRC errors\n", accepted, other_units,
	       crc_errors);
	CHECK(accepted > INPUTS / 20U && other_units > 1000U && crc_errors > INPUTS / 4U);
}

static void finish_then_check_gives_the_pdu_back(void)
{
	uint8_t sent[PDU_MAX];
	int failures_before = check_failures;

	random_bytes(sent, sizeof(sent));
	for (size_t length = 1U; length <= PDU_MAX && check_failures == failures_before; length++) {
		size_t size = FRAME_SIZE(length);

		for (unsigned int unit = 1U; unit <= UNIT_MAX; unit++) {
			uint8_t *frame = guarded_space(&frame_block, size - 1U);
			const uint8_t *pdu;
			size_t pdu_length;

			memcpy(&frame[1], sent, length);
			CHECK_INT(omnimodbus_rtu_frame_finish(frame, size - 1U, (uint8_t)unit,
							      UNIT_MAX, length),
				  0);
			frame = guarded_space(&frame_block, size);
			memcpy(&frame[1], sent, length);
			CHECK_INT(omnimodbus_rtu_frame_finish(frame, size, (uint8_t)unit, UNIT_MAX,
							      length),
				  size);
			CHECK_INT(omnimodbus_rtu_reply_check(frame, size, (uint8_t)unit, &pdu,
							     &pdu_length),
				  OMNIMODBUS_OK);
			CHECK(pdu == &frame[1]);
			CHECK_INT(pdu_length, length);
			CHECK_BYTES(&frame[1], sent, length);
		}
	}
}

/* Messages of the public function codes (APS 6) with a fixed length: first the requests. */
static const struct {
	uint8_t function;
	uint8_t length;
} fixed_messages[] = {
	{0x01, 5}, {0x02, 5}, {0x03, 5}, {0x04, 5}, {0x05, 5}, {0x06, 5}, {0x07, 1}, {0x08, 5},
	{0x0B, 1}, {0x0C, 1}, {0x11, 1}, {0x16, 7}, {0x18, 3}, {0x2B, 4}, {0x07, 2}, {0x0B, 5},
	{0x0F, 5}, {0x10, 5}, {0x81, 2}, {0x97, 2}, {0xFF, 2},
};
#define FIXED_REQUESTS 14U

/* Messages with a byte count, and its offset: first the requests. */
static const struct {
	uint8_t function;
	uint8_t count_offset;
} counted_messages[] = {
	{0x0F, 5}, {0x10, 5}, {0x14, 1}, {0x15, 1}, {0x17, 9}, {0x01, 1}, {0x02, 1},
	{0x03, 1}, {0x04, 1}, {0x0C, 1}, {0x11, 1}, {0x17, 1}, {0x18, 2},
};
#define COUNTED_REQUESTS 5U

static size_t random_fixed_pdu(uint8_t *pdu, uint32_t kinds)
{
	uint32_t i = random_below(kinds);

	pdu[0] = fixed_messages[i].function;
	if (pdu[0] == 0x2BU) {
		pdu[1] = 0x0EU;
	}
	return fixed_messages[i].length;
}

static size_t random_counted_pdu(uint8_t *pdu, uint32_t kinds)
{
	uint32_t i = random_below(kinds);
	uint32_t offset = counted_messages[i].count_offset;
	uint32_t count = random_below(PDU_MAX - offset);

	pdu[0] = counted_messages[i].function;
	if (pdu[0] == 0x18U) {
		pdu[1] = 0U;
	}
	pdu[offset] = (uint8_t)count;
	return offset + 1U + count;
}

/* Builds messages from their parts, so that the length is known without reading it. */
static size_t random_request_pdu(uint8_t *pdu)
{
	random_bytes(pdu, PDU_MAX);
	return random_below(3U) > 0U ? random_fixed_pdu(pdu, FIXED_REQUESTS)
				     : random_counted_pdu(pdu, COUNTED_REQUESTS);
}

static size_t random_public_pdu(uint8_t *pdu)
{
	uint32_t kind = random_below(8U);
	size_t length;

	random_bytes(pdu, PDU_MAX);
	if (kind < 3U) {
		return random_fixed_pdu(pdu, sizeof(fixed_messages) / sizeof(fixed_messages[0]));
	}
	if (kind < 7U) {
		return random_counted_pdu(pdu, sizeof(counted_messages) /
						       sizeof(counted_messages[0]));
	}
	pdu[0] = 0x2BU;
	pdu[1] = 0x0EU;
	pdu[6] = 0U;
	length = 7U;
	while (length + 2U <= PDU_MAX && random_below(8U) != 0U) {
		uint32_t left = (uint32_t)(PDU_MAX - length - 2U);
		uint32_t value = random_below(left < 60U ? left + 1U : 60U);

		pdu[length + 1U] = (uint8_t)value;
		pdu[6]++;
		length += 2U + value;
	}
	return length;
}

#define OWN_UNIT   17U
#define OTHER_UNIT 9U
#define LINE_BYTES 800U

static size_t random_other_frame(uint8_t *frame)
{
	size_t length = FRAME_SIZE(random_public_pdu(&frame[1]));

	frame[0] = OTHER_UNIT;
	second_crc(frame, length - 2U, &frame[length - 2U]);
	return length;
}

static size_t random_own_request(uint8_t *frame)
{
	size_t length = FRAME_SIZE(random_request_pdu(&frame[1]));

	frame[0] = OWN_UNIT;
	second_crc(frame, length - 2U, &frame[length - 2U]);
	return length;
}

/* A frame of another unit with one of these codes, whose first 8 bytes also pass as a frame, and
 * whose data go on with writes for this slave. All have a good CRC. */
static size_t frame_full_of_writes(uint8_t *frame, uint8_t function)
{
	size_t bytes = 8U + random_below(240U);
	size_t length = 5U + bytes;

	random_bytes(frame, length);
	frame[0] = OTHER_UNIT;
	frame[1] = function;
	if (function == 0x08U) {
		frame[2] = 0U;
		frame[3] = 0U;
	} else if (function == 0x10U) {
		/* The first 8 bytes are a reply, and the byte count is a part of its CRC. */
		do {
			random_bytes(&frame[2], 4U);
			second_crc(frame, 6U, &frame[6]);
		} while (frame[6] < 8U || frame[6] > 246U);
		bytes = frame[6];
		length = 9U + bytes;
	} else {
		frame[2] = (uint8_t)bytes;
	}
	second_crc(frame, 6U, &frame[6]);
	for (size_t i = 8U; i + 8U <= length - 2U; i += 8U) {
		frame[i] = random_below(2U) == 0U ? OWN_UNIT : OMNIMODBUS_RTU_BROADCAST;
		frame[i + 1U] = 0x06U;
		second_crc(&frame[i], 6U, &frame[i + 6U]);
	}
	second_crc(frame, length - 2U, &frame[length - 2U]);
	return length;
}

/* Gives a slave the line in random pieces, with silence after some, and then a pause. Returns the
 * offset of the request that it finds, or length for none. */
static size_t slave_reads(const uint8_t *line, size_t length)
{
	uint32_t piece_max = 1U + random_below(random_below(2U) == 0U ? 8U : LINE_BYTES);
	size_t start = 0U;
	size_t end = 0U;

	for (;;) {
		size_t piece = 1U + random_below(piece_max);
		enum omnimodbus_rtu_line silence = end == length            ? OMNIMODBUS_RTU_PAUSED
						   : random_below(2U) == 0U ? OMNIMODBUS_RTU_SILENT
									    : OMNIMODBUS_RTU_ACTIVE;
		struct omnimodbus_rtu_request request;
		const uint8_t *copy;
		size_t used;
		enum omnimodbus_result result;

		if (silence != OMNIMODBUS_RTU_PAUSED) {
			end += piece < length - end ? piece : length - end;
		}
		copy = guarded_copy(&frame_block, &line[start], end - start);
		result = omnimodbus_rtu_next_request(copy, end - start, silence, OWN_UNIT, &used,
						     &request);
		CHECK(used <= end - start);
		if (result == OMNIMODBUS_OK) {
			size_t offset = start + (size_t)(request.pdu - copy) - 1U;

			CHECK(silence != OMNIMODBUS_RTU_ACTIVE);
			CHECK_INT(request.unit, line[offset]);
			CHECK_INT(offset + FRAME_SIZE(request.pdu_length), length);
			return offset;
		}
		if (silence == OMNIMODBUS_RTU_PAUSED || result != OMNIMODBUS_PENDING) {
			return length;
		}
		start += used;
		CHECK(end - start <= OMNIMODBUS_RTU_FRAME_MAX);
	}
}

static void print_line(const uint8_t *line, size_t length)
{
	printf("  line:");
	for (size_t i = 0U; i < length; i++) {
		printf(" %02X", (unsigned int)line[i]);
	}
	printf("\n");
}

static void a_request_alone_is_always_found_whole(void)
{
	uint8_t line[RECEIVED_MAX];

	for (unsigned long i = 0U; i < INPUTS / 4U && check_failures == 0; i++) {
		size_t length = random_own_request(line);

		CHECK_INT(slave_reads(line, length), 0);
		if (check_failures > 0) {
			print_line(line, length);
		}
	}
}

/* Frames of another unit without a pause between them, then maybe a request for this one. */
static void a_request_behind_other_frames_is_found(void)
{
	uint8_t line[LINE_BYTES];
	unsigned long requests = 0U;
	unsigned long lost = 0U;

	for (unsigned long i = 0U; i < INPUTS / 10U && check_failures == 0; i++) {
		size_t length = random_other_frame(line);
		size_t request;
		size_t found;

		if (random_below(2U) == 0U) {
			length += random_other_frame(&line[length]);
		}
		request = length;
		if (random_below(4U) > 0U) {
			length += random_own_request(&line[length]);
			requests++;
		}
		found = slave_reads(line, length);
		/* Never anything else than the last frame. */
		CHECK(found == request || found == length);
		lost += found == request ? 0U : 1U;
		if (check_failures > 0) {
			print_line(line, length);
		}
	}
	printf("  requests: %lu sent, %lu lost\n", requests, lost);
	/* A longer length passes the CRC by chance, about one in 65536. */
	CHECK(requests > INPUTS / 20U && lost < 20U);
}

static void writes_inside_another_frame_are_never_found(void)
{
	/* The last code is not public. */
	static const uint8_t functions[] = {0x03, 0x04, 0x08, 0x10, 0x41};
	uint8_t line[LINE_BYTES];

	for (unsigned long i = 0U; i < INPUTS / 10U && check_failures == 0; i++) {
		uint8_t function = functions[random_below(sizeof(functions))];
		size_t length = frame_full_of_writes(line, function);
		size_t request;

		CHECK_INT(slave_reads(line, length), length);
		request = length;
		length += random_own_request(&line[length]);
		/* A frame of unknown length makes the request behind it unreadable. */
		CHECK_INT(slave_reads(line, length),
			  function == 0x08U || function == 0x41U ? length : request);
		if (check_failures > 0) {
			print_line(line, length);
		}
	}
}

int main(void)
{
	random_state = 0x2545F4914F6CDD1DULL;
	RUN(random_frames_agree_with_a_second_reading);
	RUN(finish_then_check_gives_the_pdu_back);
	RUN(a_request_alone_is_always_found_whole);
	RUN(a_request_behind_other_frames_is_found);
	RUN(writes_inside_another_frame_are_never_found);
	return check_result();
}
