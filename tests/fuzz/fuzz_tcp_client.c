/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A client with a server that does anything at any time, on the simulated transport.
 * Input: the settings, then for each request its function and transaction identifier, and one event
 * before each step of the client. After the end of the input the server is silent, and the client
 * must come to its result within its time limits.
 */
#include "../fake_server.h"
#include "../sim_transport.h"
#include "fuzz.h"
#include <omnimodbus/client.h>

#define MS          1000U
#define REQUESTS    6U
#define STEPS_MAX   20000U
/* One try: connect 5 s, send 1 s, first byte 1 s, whole reply 5 s. */
#define TRY_MAX_US  (12000U * MS)
#define CONNECT_US  (5000U * MS)

static struct sim sim;
static struct fake_server server;

/* The requests that the server received. It answers each one at most once, and only on the
 * connection that brought it. */
#define SENT_MAX 32U
static struct sent_request {
	uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX];
	size_t length;
	unsigned int connection;
	bool answered;
} sent[SENT_MAX];
static bool raw_bytes; /* the peer sent bytes that are no reply of send_reply() */

static uint16_t transaction_of(const uint8_t *frame)
{
	return (uint16_t)(frame[0] << 8 | frame[1]);
}

static void keep_request(struct sim *peer, const uint8_t *frame, size_t length)
{
	struct sent_request *request = &sent[peer->frames - 1U];

	REQUIRE(peer->frames <= SENT_MAX);
	memcpy(request->frame, frame, length);
	request->length = length;
	request->connection = peer->opens;
	request->answered = false;
}

/* The right reply to the last request, or to one before it. The data is the number of the request,
 * so that a reply to another request shows. */
static void send_reply(uint8_t age, uint64_t gap_us)
{
	const struct omnimodbus_access access = {.context = &server};
	uint8_t number = (uint8_t)(sim.frames - age);
	struct sent_request *request;
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];
	size_t length;

	if (age >= sim.frames || sim.count + sizeof(reply) > SIM_BYTES) {
		return;
	}
	request = &sent[number - 1U];
	if (request->answered || request->connection != sim.opens || !sim.connected) {
		return;
	}
	request->answered = true;
	server.registers[0][0] = number;
	server.registers[1][0] = number;
	for (unsigned int i = 0U; i < 8U; i++) {
		server.bits[0][i] = (number >> i) & 1U;
		server.bits[1][i] = (number >> i) & 1U;
	}
	server.server_id = &number;
	server.server_id_length = 1U;
	length = omnimodbus_server_reply(&fake_callbacks, &access,
					 &request->frame[OMNIMODBUS_TCP_HEADER_LENGTH],
					 request->length - OMNIMODBUS_TCP_HEADER_LENGTH,
					 &reply[OMNIMODBUS_TCP_HEADER_LENGTH], OMNIMODBUS_PDU_MAX);
	length = omnimodbus_tcp_frame_finish(reply, sizeof(reply), transaction_of(request->frame),
					     request->frame[6], length);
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
				value % 2U == 0U ? OMNIMODBUS_OK : OMNIMODBUS_ERROR_SYSTEM,
				value > 250U ? OMNIMODBUS_NEVER : value * 32U * (uint64_t)MS};
		}
		break;
	}
}

/* Where the client puts a result. */
struct results {
	uint16_t registers[2];
	uint8_t bits[1];
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t reply_length;
};
static const struct results untouched = {{0x7777U, 0x7777U}, {0x77U}, {0x77U, 0x77U}, 0x7777U};

/* No request before had this transaction identifier, as omnimodbus_request asks of the caller. */
static bool is_new(uint16_t transaction)
{
	for (unsigned int i = 0U; i < sim.frames; i++) {
		if (transaction_of(sent[i].frame) == transaction) {
			return false;
		}
	}
	return true;
}

/* The number that send_reply() put into the reply, or 0 if replies of this code have no data. */
static uint16_t number_in(const struct omnimodbus_request *request, const struct results *results)
{
	if (request->raw != NULL) {
		return 0U;
	}
	switch (request->function) {
	case OMNIMODBUS_READ_COILS:
	case OMNIMODBUS_READ_DISCRETE_INPUTS:
		return results->bits[0];
	case OMNIMODBUS_READ_HOLDING_REGISTERS:
	case OMNIMODBUS_READ_INPUT_REGISTERS:
	case OMNIMODBUS_WRITE_READ_REGISTERS:
		return results->registers[0];
	case OMNIMODBUS_REPORT_SERVER_ID:
		return results->reply_length == 1U ? results->reply[0] : 0xFFFFU;
	default:
		return 0U;
	}
}

static void run_request(struct omnimodbus_client *client,
			const struct omnimodbus_client_settings *settings, const uint8_t **data,
			size_t *size)
{
	static const uint8_t functions[] = {
		OMNIMODBUS_READ_HOLDING_REGISTERS,   OMNIMODBUS_READ_COILS,
		OMNIMODBUS_READ_DISCRETE_INPUTS,     OMNIMODBUS_READ_INPUT_REGISTERS,
		OMNIMODBUS_WRITE_SINGLE_COIL,        OMNIMODBUS_WRITE_SINGLE_REGISTER,
		OMNIMODBUS_WRITE_MULTIPLE_COILS,     OMNIMODBUS_REPORT_SERVER_ID,
		OMNIMODBUS_WRITE_MULTIPLE_REGISTERS, OMNIMODBUS_MASK_WRITE_REGISTER,
		OMNIMODBUS_WRITE_READ_REGISTERS,
	};
	static const uint16_t values[2] = {0x1234U, 0x5678U};
	static const uint8_t bits[1] = {0xA5U};
	static const uint8_t raw[] = {0x64U, 0x01U};
	const uint8_t kind = take_byte(data, size);
	const uint8_t choice = take_byte(data, size);
	const uint8_t function = functions[kind % sizeof(functions)];
	struct results results = untouched;
	struct omnimodbus_request request = {
		.unit = choice,
		.function = function,
		/* Only the reads use the address with the number of the request. */
		.address = function >= OMNIMODBUS_WRITE_SINGLE_COIL &&
					   function < OMNIMODBUS_WRITE_READ_REGISTERS
				   ? 100U
				   : 0U,
		.quantity = function <= OMNIMODBUS_READ_DISCRETE_INPUTS ||
					    function == OMNIMODBUS_WRITE_MULTIPLE_COILS
				    ? 8U
				    : 2U,
		.write_address = 100U,
		.write_quantity = 2U,
		.and_mask = 0x00FFU,
		.write_registers = values,
		.write_bits = bits,
		.registers = results.registers,
		.bits = results.bits,
		.reply = results.reply,
		.reply_size = sizeof(results.reply),
		.reply_length = &results.reply_length,
	};
	const uint16_t last = sim.frames > 0U ? transaction_of(sent[sim.frames - 1U].frame) : 0U;
	const unsigned int frames = sim.frames;
	const unsigned int opens = sim.opens;
	uint64_t silent_since = sim.now_us;
	enum omnimodbus_result result = OMNIMODBUS_PENDING;

	if (kind >= 240U) {
		request.raw = raw;
		request.raw_length = sizeof(raw);
	}
	/* One that the automatic ones meet soon. */
	request.transaction = (uint16_t)(last + 1U + choice % 4U);
	request.set_transaction = (choice & 16U) == 0U && is_new(request.transaction);
	REQUIRE(omnimodbus_client_start(client, &request) == OMNIMODBUS_OK);
	for (unsigned int steps = 0U; result == OMNIMODBUS_PENDING; steps++) {
		REQUIRE(steps < STEPS_MAX);
		if (*size > 0U) {
			next_event(data, size);
			silent_since = sim.now_us;
		} else {
			sim_wait(&sim, omnimodbus_client_deadline(client));
		}
		result = omnimodbus_client_step(client);
	}
	REQUIRE(sim.now_us - silent_since <=
		(settings->retries + 1U) * (uint64_t)TRY_MAX_US + CONNECT_US);
	REQUIRE(sim.frames - frames <= settings->retries + 1U);
	REQUIRE(sim.opens - opens <= (settings->reconnect ? 1U : 0U));
	if (result == OMNIMODBUS_OK) {
		uint16_t number = number_in(&request, &results);

		REQUIRE(raw_bytes || number == 0U || number == sim.frames);
	} else if (request.raw == NULL) {
		REQUIRE(memcmp(&results, &untouched, sizeof(results)) == 0);
	}
	for (unsigned int i = frames + 1U; i < sim.frames; i++) {
		REQUIRE(transaction_of(sent[i].frame) != transaction_of(sent[i - 1U].frame));
	}
	REQUIRE(omnimodbus_client_deadline(client) == OMNIMODBUS_NEVER);
	REQUIRE(sim.events == 0U);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct omnimodbus_client client = {0};
	uint8_t setup = take_byte(&data, &size);
	const struct omnimodbus_client_settings settings = {
		.reconnect = (setup & 1U) != 0U,
		.retries = (setup >> 1) % 4U,
		.reply_gap_ms = (setup & 8U) != 0U ? 50U : 0U,
	};

	sim_init(&sim);
	sim.on_request = keep_request;
	raw_bytes = false;
	next_event(&data, &size);
	REQUIRE(omnimodbus_client_open(&client, &sim.transport, &settings) == OMNIMODBUS_OK);
	for (unsigned int i = 0U; i < REQUESTS; i++) {
		run_request(&client, &settings, &data, &size);
	}
	omnimodbus_client_close(&client);
	REQUIRE(check_failures == 0);
	return 0;
}
