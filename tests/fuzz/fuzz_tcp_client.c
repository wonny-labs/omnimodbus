/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A client with a server that does anything at any time, on the simulated transport.
 * Input: the settings, then one event before each step of the client. After the end of the input
 * the server is silent, and the client must come to its result within its time limits.
 */
#include "../fake_server.h"
#include "../sim_transport.h"
#include "fuzz.h"
#include <omnimodbus/client.h>

#define MS          1000U
#define REQUESTS    3U
#define STEPS_MAX   20000U
/* One try: connect 5 s, send 1 s, first byte 1 s, whole reply 5 s. */
#define TRY_MAX_US  (12000U * MS)
#define CONNECT_US  (5000U * MS)

static struct sim sim;
static struct fake_server server;

/* The last whole request. */
static uint8_t last_request[OMB_TCP_FRAME_MAX];
static bool raw_bytes; /* the peer sent bytes that are no reply of send_reply() */

static uint16_t transaction_of(const uint8_t *frame)
{
	return (uint16_t)(frame[0] << 8 | frame[1]);
}

static void keep_request(struct sim *peer, const uint8_t *frame, size_t length)
{
	(void)peer;
	memcpy(last_request, frame, length);
}

/* The right reply to the last request, or to one before it. The first register is the transaction
 * identifier, so that a reply to another request shows. */
static void send_reply(uint8_t age, uint64_t gap_us)
{
	const struct omb_access access = {.context = &server};
	uint16_t transaction = (uint16_t)(transaction_of(last_request) - age);
	uint8_t reply[OMB_TCP_FRAME_MAX];
	size_t length;

	if (sim.frames == 0U || sim.count + sizeof(reply) > SIM_BYTES) {
		return;
	}
	server.registers[0][0] = transaction;
	length = omb_server_reply(&fake_callbacks, &access, &last_request[OMB_TCP_HEADER_LENGTH],
				  5U, &reply[OMB_TCP_HEADER_LENGTH], OMB_PDU_MAX);
	length = omb_tcp_frame_finish(reply, sizeof(reply), transaction, last_request[6], length);
	sim_peer_sends(&sim, reply, length, 0U, gap_us);
}

static void next_event(const uint8_t **data, size_t *size)
{
	uint8_t event = take_byte(data, size);
	uint8_t value = take_byte(data, size);

	switch (event % 9U) {
	case 0:
		sim.now_us += value * 8U * (uint64_t)MS;
		break;
	case 1:
		raw_bytes = true;
		for (; value > 0U && *size > 0U && sim.count < SIM_BYTES; value--) {
			uint8_t byte = take_byte(data, size);

			sim_peer_sends(&sim, &byte, 1U, 0U, 0U);
		}
		break;
	case 2:
	case 3:
		send_reply(0U, value * (uint64_t)MS);
		break;
	case 4:
		send_reply(value, 0U);
		break;
	case 5:
		sim.closed_us = sim.now_us + value * (uint64_t)MS;
		break;
	case 6:
		sim.receive_max = 1U + value % 16U;
		sim.send_max = 1U + value / 16U;
		break;
	case 7:
		sim.send_free_us = sim.now_us + value * 8U * (uint64_t)MS;
		break;
	default:
		if (sim.opens < SIM_SCRIPT) {
			sim.script[sim.opens] = (struct sim_open){
				value % 2U == 0U ? OMB_OK : OMB_ERROR_SYSTEM,
				value > 250U ? OMB_NEVER : value * 32U * (uint64_t)MS};
		}
		break;
	}
}

static void run_request(struct omb_client *client, const struct omb_client_settings *settings,
			const uint8_t **data, size_t *size)
{
	uint16_t registers[2] = {0x7777U, 0x7777U};
	const struct omb_request request = {
		.function = OMB_READ_HOLDING_REGISTERS, .quantity = 2, .registers = registers};
	const unsigned int frames = sim.frames;
	const unsigned int opens = sim.opens;
	uint64_t silent_since = sim.now_us;
	enum omb_result result = OMB_PENDING;

	REQUIRE(omb_client_start(client, &request) == OMB_OK);
	for (unsigned int steps = 0U; result == OMB_PENDING; steps++) {
		REQUIRE(steps < STEPS_MAX);
		if (*size > 0U) {
			next_event(data, size);
			silent_since = sim.now_us;
		} else {
			sim_wait(&sim, omb_client_deadline(client));
		}
		result = omb_client_step(client);
	}
	REQUIRE(sim.now_us - silent_since <=
		(settings->retries + 1U) * (uint64_t)TRY_MAX_US + CONNECT_US);
	REQUIRE(sim.frames - frames <= settings->retries + 1U);
	REQUIRE(sim.opens - opens <= (settings->reconnect ? 1U : 0U));
	if (result == OMB_OK) {
		REQUIRE(raw_bytes || registers[0] == transaction_of(last_request));
	} else {
		REQUIRE(registers[0] == 0x7777U && registers[1] == 0x7777U);
	}
	REQUIRE(omb_client_deadline(client) == OMB_NEVER);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct omb_client client = {0};
	uint8_t setup = take_byte(&data, &size);
	const struct omb_client_settings settings = {
		.reconnect = (setup & 1U) != 0U,
		.retries = (setup >> 1) % 4U,
		.reply_gap_ms = (setup & 8U) != 0U ? 50U : 0U,
	};

	sim_init(&sim);
	sim.on_request = keep_request;
	raw_bytes = false;
	next_event(&data, &size);
	REQUIRE(omb_client_open(&client, &sim.transport, &settings) == OMB_OK);
	for (unsigned int i = 0U; i < REQUESTS; i++) {
		run_request(&client, &settings, &data, &size);
	}
	omb_client_close(&client);
	REQUIRE(check_failures == 0);
	return 0;
}
