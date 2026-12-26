/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A small TCP server for the test of the client example; peer_main.h says how to start it, and
 * peer_registers.h which data it has.
 *
 * It serves one connection after the other and has no time limits, so it is no example of a server.
 */
#define _POSIX_C_SOURCE 200809L

#include "peer_main.h"
#include "peer_registers.h"
#include <omnimodbus/tcp_frame.h>

/* Returns false when the connection is of no more use. */
static bool answer(int connection, const struct omnimodbus_tcp_frame *request)
{
	const struct omnimodbus_access access = {.unit = request->unit};
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];
	size_t length =
		omnimodbus_server_reply(&peer_callbacks, &access, request->pdu, request->pdu_length,
					&reply[OMNIMODBUS_TCP_HEADER_LENGTH], OMNIMODBUS_PDU_MAX);

	length = omnimodbus_tcp_frame_finish(reply, sizeof(reply), request->transaction,
					     request->unit, length);
	return send(connection, reply, length, MSG_NOSIGNAL) == (ssize_t)length;
}

static void serve(int connection)
{
	struct omnimodbus_tcp_decoder decoder = {0};
	struct omnimodbus_tcp_frame request;
	bool good = true;

	while (good) {
		uint8_t bytes[OMNIMODBUS_TCP_FRAME_MAX];
		const uint8_t *data = bytes;
		ssize_t count =
			recv(connection, bytes, omnimodbus_tcp_decoder_missing(&decoder), 0);
		size_t length = count > 0 ? (size_t)count : 0U;

		good = count > 0 &&
		       omnimodbus_tcp_decode(&decoder, &data, &length, &request) == OMNIMODBUS_OK;
		if (good && request.pdu != NULL) {
			good = answer(connection, &request);
		}
	}
}

int main(int argc, char **argv)
{
	peer_registers_init();
	return peer_main(argc, argv, serve);
}
