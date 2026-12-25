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

static enum omb_result expected_result(const uint8_t *frame, size_t length, uint8_t unit)
{
	uint8_t crc[2];

	if (length > 256U) {
		return OMB_ERROR_FRAME_TOO_LONG;
	}
	if (length < 4U) {
		return OMB_ERROR_MALFORMED;
	}
	second_crc(frame, length - 2U, crc);
	if (frame[length - 2U] != crc[0] || frame[length - 1U] != crc[1]) {
		return OMB_ERROR_CHECKSUM;
	}
	return unit != 0U && frame[0] == unit ? OMB_OK : OMB_ERROR_UNIT_MISMATCH;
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
		return OMB_RTU_BROADCAST;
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
		enum omb_result result =
			omb_rtu_reply_check(copy, length, unit, &pdu, &pdu_length);

		CHECK_INT(result, expected_result(frame, length, unit));
		CHECK(pdu == (result == OMB_OK ? &copy[1] : NULL));
		CHECK_INT(pdu_length, result == OMB_OK ? length - 3U : 0U);
		accepted += result == OMB_OK ? 1U : 0U;
		other_units += result == OMB_ERROR_UNIT_MISMATCH ? 1U : 0U;
		crc_errors += result == OMB_ERROR_CHECKSUM ? 1U : 0U;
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
			CHECK_INT(omb_rtu_frame_finish(frame, size - 1U, (uint8_t)unit, UNIT_MAX,
						       length),
				  0);
			frame = guarded_space(&frame_block, size);
			memcpy(&frame[1], sent, length);
			CHECK_INT(omb_rtu_frame_finish(frame, size, (uint8_t)unit, UNIT_MAX,
						       length),
				  size);
			CHECK_INT(omb_rtu_reply_check(frame, size, (uint8_t)unit, &pdu,
						      &pdu_length),
				  OMB_OK);
			CHECK(pdu == &frame[1]);
			CHECK_INT(pdu_length, length);
			CHECK_BYTES(&frame[1], sent, length);
		}
	}
}

/* Messages of the public function codes (APS 6) with a fixed length. */
static const struct {
	uint8_t function;
	uint8_t length;
} fixed_messages[] = {
	{0x01, 5}, {0x02, 5}, {0x03, 5}, {0x04, 5}, {0x05, 5}, {0x06, 5}, {0x07, 1}, {0x07, 2},
	{0x08, 5}, {0x0B, 1}, {0x0B, 5}, {0x0C, 1}, {0x0F, 5}, {0x10, 5}, {0x11, 1}, {0x16, 7},
	{0x18, 3}, {0x2B, 4}, {0x81, 2}, {0x97, 2}, {0xFF, 2},
};

/* Messages with a byte count, and its offset. */
static const struct {
	uint8_t function;
	uint8_t count_offset;
} counted_messages[] = {
	{0x01, 1}, {0x02, 1}, {0x03, 1}, {0x04, 1}, {0x0C, 1}, {0x0F, 5}, {0x10, 5},
	{0x11, 1}, {0x14, 1}, {0x15, 1}, {0x17, 1}, {0x17, 9}, {0x18, 2},
};

/* Builds a message from its parts, so that its length is known without reading it. */
static size_t random_public_pdu(uint8_t *pdu)
{
	uint32_t kind = random_below(8U);
	size_t length;

	random_bytes(pdu, PDU_MAX);
	if (kind < 3U) {
		uint32_t i = random_below(sizeof(fixed_messages) / sizeof(fixed_messages[0]));

		pdu[0] = fixed_messages[i].function;
		if (pdu[0] == 0x2BU) {
			pdu[1] = 0x0EU;
		}
		return fixed_messages[i].length;
	}
	if (kind < 7U) {
		uint32_t i = random_below(sizeof(counted_messages) / sizeof(counted_messages[0]));
		uint32_t offset = counted_messages[i].count_offset;
		uint32_t count = random_below(PDU_MAX - offset);

		pdu[0] = counted_messages[i].function;
		if (pdu[0] == 0x18U) {
			pdu[1] = 0U;
		}
		pdu[offset] = (uint8_t)count;
		return offset + 1U + count;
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

static bool crc_is_good(const uint8_t *frame, size_t length)
{
	uint8_t crc[2];

	second_crc(frame, length - 2U, crc);
	return frame[length - 2U] == crc[0] && frame[length - 1U] == crc[1];
}

/* A part of the bytes on a line, as they arrive: a frame, maybe damaged, and what follows it. */
static void the_end_of_random_frames_is_found(void)
{
	uint8_t line[RECEIVED_MAX];
	unsigned long found_whole = 0U;
	unsigned long found_by_chance = 0U;
	unsigned long refused = 0U;

	for (unsigned long i = 0U; i < INPUTS / 4U && check_failures == 0; i++) {
		size_t length;
		size_t received;
		size_t found = 999U;
		bool damaged = random_below(4U) == 0U;
		bool paused = random_below(4U) == 0U;
		enum omb_result result;

		random_bytes(line, sizeof(line));
		length = FRAME_SIZE(random_public_pdu(&line[1]));
		second_crc(line, length - 2U, &line[length - 2U]);
		if (damaged) {
			line[random_below((uint32_t)length)] ^= (uint8_t)(1U << random_below(8U));
		}
		received = random_below(2U) == 0U ? 1U + random_below((uint32_t)length)
						  : length + random_below((uint32_t)(RECEIVED_MAX -
										     length + 1U));
		result = omb_rtu_next_frame(guarded_copy(&frame_block, line, received), received,
					    paused, &found);
		if (result == OMB_OK) {
			CHECK(found >= 4U && found <= 256U && found <= received);
			CHECK(crc_is_good(line, found));
			/* A shorter length passes the CRC only by chance. */
			CHECK(damaged || found <= length);
			found_whole += found == length ? 1U : 0U;
			found_by_chance += found == length ? 0U : 1U;
		} else {
			CHECK_INT(found, 0);
			CHECK(damaged || received < length);
			CHECK(result != OMB_PENDING || (!paused && received <= 256U));
			CHECK(damaged || paused || result == OMB_PENDING);
			refused += result != OMB_PENDING ? 1U : 0U;
		}
		if (check_failures > 0) {
			printf("  input %lu, frame of %zu, %zu received:", i, length, received);
			for (size_t j = 0U; j < received; j++) {
				printf(" %02X", (unsigned int)line[j]);
			}
			printf("\n");
		}
	}
	printf("  ends: %lu found, %lu by chance, %lu refused\n", found_whole, found_by_chance,
	       refused);
	CHECK(found_whole > INPUTS / 20U && refused > 1000U);
	/* About one in 65536 for each length that was tried. */
	CHECK(found_by_chance < 100U);
}

int main(void)
{
	random_state = 0x2545F4914F6CDD1DULL;
	RUN(random_frames_agree_with_a_second_reading);
	RUN(finish_then_check_gives_the_pdu_back);
	RUN(the_end_of_random_frames_is_found);
	return check_result();
}
