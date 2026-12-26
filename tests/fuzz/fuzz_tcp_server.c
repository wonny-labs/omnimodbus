/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A server with clients that do anything at any time, on the simulated transport.
 * Input: the settings, then one event before each step of the server. After the end of the input the
 * clients are silent, and the server must come to rest within its time limits. Each client must then
 * have got exactly the replies to its whole requests, in their order.
 */
#include "../fake_server.h"
#include "../sim_server.h"
#include "fuzz.h"
#include <omnimodbus/server.h>

#define MS          1000U
#define CONNECTIONS 4U
#define STEPS_MAX   20000U
/* Bytes and pauses that the input has already planned take up to 9 s; a request and a reply have 5 s
 * each, and an idle connection less than 1 s. */
#define REST_MAX_US (30000U * MS)

static struct sim_server sim;
static struct fake_server data_of_server;
static struct omnimodbus_server_connection connections[CONNECTIONS];
static struct {
	bool held;
	unsigned int requests; /* in this step */
} lock;

static void begin_request(void *context)
{
	REQUIRE(context == &data_of_server && !lock.held);
	lock.held = true;
	lock.requests++;
}

static void end_request(void *context)
{
	REQUIRE(context == &data_of_server && lock.held);
	lock.held = false;
}

static bool accept_most(void *context, const struct omnimodbus_address *peer)
{
	REQUIRE(context == &data_of_server && peer->family == 4U);
	return peer->bytes[3] != 7U;
}

static void check_trace(void *context, const struct omnimodbus_trace_event *event)
{
	(void)context;
	REQUIRE(event->channel < CONNECTIONS);
	REQUIRE(event->length > 0U && event->length <= OMNIMODBUS_TCP_FRAME_MAX);
	REQUIRE(!event->sent || event->result == OMNIMODBUS_OK);
}

/* A whole request with a good header; the PDU is that of the input. */
static void send_frame(struct sim_peer *peer, uint8_t length, uint64_t gap_us, const uint8_t **data,
		       size_t *size)
{
	uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX];
	size_t pdu_length = 1U + length % OMNIMODBUS_PDU_MAX;

	if (peer->count + sizeof(frame) > SIM_PEER_BYTES) {
		return;
	}
	for (size_t i = 0U; i < pdu_length; i++) {
		frame[OMNIMODBUS_TCP_HEADER_LENGTH + i] = take_byte(data, size);
	}
	pdu_length = omnimodbus_tcp_frame_finish(
		frame, sizeof(frame), (uint16_t)(peer->count * 251U), length, pdu_length);
	sim_peer_sends(&sim, peer, frame, pdu_length, 0U, gap_us);
}

static void next_event(const uint8_t **data, size_t *size)
{
	uint8_t event = take_byte(data, size);
	uint8_t value = take_byte(data, size);
	struct sim_peer *peer = &sim.peers[event / 16U % SIM_PEERS];

	switch (event % 16U) {
	case 0:
	case 1:
		sim.now_us += value * 8U * (uint64_t)MS;
		break;
	case 2:
	case 3:
	case 4:
		if (peer->state == SIM_COMING && peer->arrives_us == OMNIMODBUS_NEVER) {
			peer->arrives_us = sim.now_us;
		}
		break;
	case 5:
		for (value %= 32U; value > 0U && *size > 0U && peer->count < SIM_PEER_BYTES;
		     value--) {
			uint8_t byte = take_byte(data, size);

			sim_peer_sends(&sim, peer, &byte, 1U, 0U, 0U);
		}
		break;
	case 6:
	case 7:
	case 8:
		send_frame(peer, value % 16U, 0U, data, size);
		break;
	case 9:
		send_frame(peer, value, value * 32U, data, size);
		break;
	case 10:
		peer->closed_us = sim.now_us + value * (uint64_t)MS;
		break;
	case 11:
		peer->receive_max = 1U + value % 16U;
		peer->send_max = 1U + value / 16U;
		break;
	case 12:
		peer->send_free_us = value > 250U ? OMNIMODBUS_NEVER
						  : sim.now_us + value * 32U * (uint64_t)MS;
		break;
	case 13:
		sim.accept_error = value % 2U == 0U ? OMNIMODBUS_OK : OMNIMODBUS_ERROR_BUSY;
		break;
	case 14:
		peer->receive_error = value > 200U ? OMNIMODBUS_ERROR_SYSTEM : OMNIMODBUS_OK;
		break;
	default:
		peer->send_error = value > 200U ? OMNIMODBUS_ERROR_CLOSED : OMNIMODBUS_OK;
		break;
	}
}

static size_t length_field(const uint8_t *frame)
{
	return (size_t)frame[4] << 8 | frame[5];
}

/* Compares what the client got with what the server took from it. */
static void check_replies(const struct sim_peer *peer)
{
	size_t asked = 0U;
	size_t answered = 0U;

	while (answered < peer->received_count) {
		const uint8_t *request = &peer->bytes[asked];
		const uint8_t *reply = &peer->received[answered];
		size_t left = peer->received_count - answered;

		/* Only a whole request with a good header has a reply. */
		REQUIRE(asked + OMNIMODBUS_TCP_HEADER_LENGTH < peer->taken);
		REQUIRE(request[2] == 0U && request[3] == 0U);
		REQUIRE(length_field(request) >= 2U && length_field(request) <= 254U);
		asked += 6U + length_field(request);
		REQUIRE(asked <= peer->taken);

		if (left <= OMNIMODBUS_TCP_HEADER_LENGTH || left < 6U + length_field(reply)) {
			REQUIRE(peer->state != SIM_CONNECTED); /* the end of a cut reply */
			return;
		}
		REQUIRE(memcmp(request, reply, 4U) == 0 && request[6] == reply[6]);
		REQUIRE((request[7] & 0x7FU) == (reply[7] & 0x7FU));
		REQUIRE(length_field(reply) >= 2U && length_field(reply) <= 254U);
		answered += 6U + length_field(reply);
	}
	/* At rest, a client that is still connected has all its replies. */
	REQUIRE(peer->state != SIM_CONNECTED || (asked == peer->taken && asked == peer->count));
}

static void step(struct omnimodbus_server *server)
{
	lock.requests = 0U;
	REQUIRE(omnimodbus_server_step(server) == OMNIMODBUS_OK);
	REQUIRE(!lock.held && lock.requests <= server->settings.connection_count);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const uint8_t setup = take_byte(&data, &size);
	const struct omnimodbus_server_settings settings = {
		.callbacks = &fake_callbacks,
		.context = &data_of_server,
		.connections = connections,
		.connection_count = 1U + setup % CONNECTIONS,
		.accept = accept_most,
		.begin = begin_request,
		.end = end_request,
		.message_gap_ms = (setup & 4U) != 0U ? 50U : 0U,
		.idle_ms = (setup & 8U) != 0U ? 700U : 0U,
		.replace_idle_ms = (setup & 16U) != 0U ? 1U : 0U,
		.trace = check_trace,
	};
	struct omnimodbus_server server = {0};
	uint64_t silent_since;
	unsigned int steps = 0U;

	sim_server_init(&sim, CONNECTIONS);
	data_of_server.server_id = (const uint8_t *)"\x07\xFF";
	data_of_server.server_id_length = 2U;
	REQUIRE(omnimodbus_server_open(&server, &sim.transport, &settings) == OMNIMODBUS_OK);
	while (size > 0U) {
		next_event(&data, &size);
		step(&server);
	}
	sim.accept_error = OMNIMODBUS_OK;
	silent_since = sim.now_us;
	for (;;) {
		uint64_t next = sim_earlier(omnimodbus_server_deadline(&server),
					    sim_server_next_event(&sim));

		if (next == OMNIMODBUS_NEVER) {
			break;
		}
		REQUIRE(++steps < STEPS_MAX);
		sim_server_wait(&sim, next);
		step(&server);
	}
	REQUIRE(sim.now_us - silent_since <= REST_MAX_US);
	for (unsigned int i = 0U; i < SIM_PEERS; i++) {
		check_replies(&sim.peers[i]);
	}
	omnimodbus_server_close(&server);
	for (unsigned int i = 0U; i < SIM_PEERS; i++) {
		REQUIRE(sim.peers[i].state != SIM_CONNECTED && sim.peers[i].state != SIM_TAKEN);
	}
	REQUIRE(!sim.listening);
	REQUIRE(check_failures == 0);
	return 0;
}
