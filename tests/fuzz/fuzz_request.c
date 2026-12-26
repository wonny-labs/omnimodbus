/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A request to a server. Input: the request PDU. fake_server.h checks the calls of the callbacks.
 */
#include "../fake_server.h"
#include "fuzz.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static struct fake_server server = {.server_id = (const uint8_t *)"\x07\xFF",
					    .server_id_length = 2U};
	const struct omnimodbus_access access = {.context = &server, .unit = 1U};
	uint8_t *request = exact_copy(data, size);
	uint8_t *reply = malloc(OMNIMODBUS_PDU_MAX);
	size_t length;

	REQUIRE(reply != NULL);
	length = omnimodbus_server_reply(&fake_callbacks, &access, request, size, reply,
					 OMNIMODBUS_PDU_MAX);
	REQUIRE(length <= OMNIMODBUS_PDU_MAX && (length == 0U) == (size == 0U));
	if (length > 0U) {
		REQUIRE((reply[0] & 0x7FU) == (request[0] & 0x7FU));
	}
	REQUIRE(check_failures == 0);
	free(request);
	free(reply);
	return 0;
}
