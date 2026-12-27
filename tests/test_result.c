/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The values of the results and their texts.
 */
#include "check.h"
#include <omnimodbus/pdu.h>

/* Literals, because applications store and compare these numbers. */
static const struct {
	enum omb_result result;
	int value;
} results[] = {
	{OMB_OK, 0x00},
	{OMB_ILLEGAL_FUNCTION, 0x01},
	{OMB_ILLEGAL_DATA_ADDRESS, 0x02},
	{OMB_ILLEGAL_DATA_VALUE, 0x03},
	{OMB_SERVER_DEVICE_FAILURE, 0x04},
	{OMB_ACKNOWLEDGE, 0x05},
	{OMB_SERVER_DEVICE_BUSY, 0x06},
	{OMB_MEMORY_PARITY_ERROR, 0x08},
	{OMB_GATEWAY_PATH_UNAVAILABLE, 0x0A},
	{OMB_GATEWAY_TARGET_FAILED, 0x0B},
	/* Above one byte, so that no exception code equals them. */
	{OMB_ERROR_MALFORMED, 0x100},
	{OMB_ERROR_FUNCTION_MISMATCH, 0x101},
	{OMB_ERROR_PROTOCOL_ID, 0x102},
	{OMB_ERROR_LENGTH_FIELD, 0x103},
	{OMB_ERROR_FRAME_TOO_LONG, 0x104},
	{OMB_ERROR_CHECKSUM, 0x105},
	{OMB_ERROR_UNIT_MISMATCH, 0x106},
	{OMB_ERROR_TIMEOUT, 0x107},
	{OMB_ERROR_CLOSED, 0x108},
	{OMB_ERROR_SYSTEM, 0x109},
	{OMB_ERROR_ARGUMENT, 0x10A},
	{OMB_ERROR_BUSY, 0x10B},
	{OMB_ERROR_NOT_SUPPORTED, 0x10C},
	{OMB_ERROR_HOST, 0x10D},
	{OMB_ERROR_LINE, 0x10E},
	{OMB_ERROR_NOT_OPEN, 0x10F},
	{OMB_ERROR_ALREADY_OPEN, 0x110},
	{OMB_PENDING, 0x200},
};
#define RESULTS (sizeof(results) / sizeof(results[0]))

/* The other exception codes have no name, but a server may send them, and a client then returns
 * them. */
static bool is_exception(int value)
{
	return value >= 0x01 && value <= 0xFF;
}

static bool has_name(int value)
{
	for (size_t i = 0U; i < RESULTS; i++) {
		if (results[i].value == value) {
			return true;
		}
	}
	return false;
}

static void the_results_keep_their_values(void)
{
	for (size_t i = 0U; i < RESULTS; i++) {
		CHECK_INT(results[i].result, results[i].value);
	}
}

static void each_result_has_a_text_of_its_own(void)
{
	for (size_t i = 0U; i < RESULTS; i++) {
		const char *text = omb_result_text(results[i].result);

		CHECK(strlen(text) > 0U);
		CHECK(strcmp(text, "unknown result") != 0);
		for (size_t j = 0U; j < i; j++) {
			CHECK(strcmp(text, omb_result_text(results[j].result)) != 0);
		}
	}
}

static void every_other_value_has_a_common_text(void)
{
	for (int value = 0; value <= 0x3FF; value++) {
		if (!has_name(value)) {
			const char *text = omb_result_text((enum omb_result)value);

			CHECK(strcmp(text, is_exception(value)
						   ? "exception that the specification does not define"
						   : "unknown result") == 0);
		}
	}
}

int main(void)
{
	RUN(the_results_keep_their_values);
	RUN(each_result_has_a_text_of_its_own);
	RUN(every_other_value_has_a_common_text);
	return check_result();
}
