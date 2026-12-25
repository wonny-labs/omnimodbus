/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A small TCP server for the test of the client example; peer_main.h says how to start it. It has
 * 100 holding registers from address 0, and each one first holds ten times its address.
 *
 * It serves one connection after the other and has no time limits, so it is no example of a server.
 */
#define _POSIX_C_SOURCE 200809L

#include "peer_main.h"
#include <omnimodbus/tcp_frame.h>

#define REGISTERS 100U

static uint16_t holding[REGISTERS];

static uint8_t read_registers(const struct omb_access *access, enum omb_table table,
			      uint16_t address, uint16_t quantity, uint16_t *registers)
{
	(void)access;
	if (table != OMB_HOLDING_REGISTERS) {
		return OMB_ILLEGAL_FUNCTION;
	}
	if ((size_t)address + quantity > REGISTERS) {
		return OMB_ILLEGAL_DATA_ADDRESS;
	}
	memcpy(registers, &holding[address], quantity * sizeof(holding[0]));
	return OMB_OK;
}

static uint8_t write_registers(const struct omb_access *access, uint16_t address,
			       uint16_t quantity, const uint16_t *registers)
{
	(void)access;
	if ((size_t)address + quantity > REGISTERS) {
		return OMB_ILLEGAL_DATA_ADDRESS;
	}
	memcpy(&holding[address], registers, quantity * sizeof(holding[0]));
	return OMB_OK;
}

static const struct omb_server_callbacks callbacks = {
	.read_registers = read_registers,
	.write_registers = write_registers,
};

/* Returns false when the connection is of no more use. */
static bool answer(int connection, const struct omb_tcp_frame *request)
{
	const struct omb_access access = {.unit = request->unit};
	uint8_t reply[OMB_TCP_FRAME_MAX];
	size_t length = omb_server_reply(&callbacks, &access, request->pdu, request->pdu_length,
					 &reply[OMB_TCP_HEADER_LENGTH], OMB_PDU_MAX);

	length = omb_tcp_frame_finish(reply, sizeof(reply), request->transaction, request->unit,
				      length);
	return send(connection, reply, length, MSG_NOSIGNAL) == (ssize_t)length;
}

static void serve(int connection)
{
	struct omb_tcp_decoder decoder = {0};
	struct omb_tcp_frame request;
	bool good = true;

	while (good) {
		uint8_t bytes[OMB_TCP_FRAME_MAX];
		const uint8_t *data = bytes;
		ssize_t count = recv(connection, bytes, omb_tcp_decoder_missing(&decoder), 0);
		size_t length = count > 0 ? (size_t)count : 0U;

		good = count > 0 && omb_tcp_decode(&decoder, &data, &length, &request) == OMB_OK;
		if (good && request.pdu != NULL) {
			good = answer(connection, &request);
		}
	}
}

int main(int argc, char **argv)
{
	for (uint16_t i = 0U; i < REGISTERS; i++) {
		holding[i] = (uint16_t)(10U * i);
	}
	return peer_main(argc, argv, serve);
}
