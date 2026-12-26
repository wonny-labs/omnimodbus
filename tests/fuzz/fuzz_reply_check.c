/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A reply of a server. Input: the length of the request, the request PDU, the reply PDU.
 */
#include "fuzz.h"
#include <omnimodbus/pdu.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	size_t request_length = take_byte(&data, &size);
	uint8_t *request;
	uint8_t *reply;
	const uint8_t *values;
	size_t reply_length;
	enum omnimodbus_result result;

	request_length = request_length < size ? request_length : size;
	reply_length = size - request_length;
	request = exact_copy(data, request_length);
	reply = exact_copy(&data[request_length], reply_length);
	result = omnimodbus_reply_check(request, request_length, reply, reply_length, &values);
	if (values != NULL) {
		REQUIRE(result == OMNIMODBUS_OK);
		/* The byte count tells how many values there are, and all of them are inside. */
		REQUIRE(values == &reply[2] && reply_length == 2U + (size_t)reply[1]);
	}
	if (result == OMNIMODBUS_OK) {
		REQUIRE(reply[0] == request[0]);
	}
	free(request);
	free(reply);
	return 0;
}
