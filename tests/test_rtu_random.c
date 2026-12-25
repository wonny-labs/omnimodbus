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
			CHECK_INT(omb_rtu_frame_finish(frame, size - 1U, (uint8_t)unit, length),
				  0);
			frame = guarded_space(&frame_block, size);
			memcpy(&frame[1], sent, length);
			CHECK_INT(omb_rtu_frame_finish(frame, size, (uint8_t)unit, length),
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

int main(void)
{
	random_state = 0x2545F4914F6CDD1DULL;
	RUN(random_frames_agree_with_a_second_reading);
	RUN(finish_then_check_gives_the_pdu_back);
	return check_result();
}
