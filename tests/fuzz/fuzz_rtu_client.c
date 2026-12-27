/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The master of a serial line on which anything can happen at any time, on the simulated transport.
 * Input: the settings, then for each request its function and unit, and one event before each step
 * of the client. After the end of the input the line is silent, and the client must come to its
 * result within its time limits.
 */
#include "../fake_server.h"
#include "../sim_transport.h"
#include "fuzz.h"
#include <omnimodbus/client.h>
#include <omnimodbus/rtu_frame.h>

#define MS         1000U
#define REQUESTS   6U
#define STEPS_MAX  20000U
#define UNIT       5U
#define REPLY_US   (100U * (uint64_t)MS)
/* One try: the quiet time after the one before, a silent line, sending, the reply. The longest
 * request here has 18 bytes, and the longest frame of a slave 256 pieces with a gap. */
#define TRY_MAX_US (4U * REPLY_US + 40U * CHARACTER + 256U * GAP)
#define CHARACTER  1146U
#define SILENCE    4011U
#define GAP        20000U
#define LINE_BYTES (SIM_BYTES / 3U) /* leaves space for the echoes */

static struct sim sim;
static struct fake_server server;

static uint8_t request_frame[OMNIMODBUS_RTU_FRAME_MAX]; /* the last one */
static size_t request_length;
static bool certain;         /* the slave sent nothing but its reply to the last request */
static bool replied;         /* to the last request */
static uint64_t not_before_us; /* the end of the time for the reply that was damaged */

static void keep_request(struct sim *line, const uint8_t *frame, size_t length)
{
	/* The line has been silent. A request that leaves in pieces began earlier than now. */
	REQUIRE(line->send_max < length || line->now_us >= line->received_us + SILENCE);
	REQUIRE(line->now_us >= not_before_us);
	memcpy(request_frame, frame, length);
	request_length = length;
	/* A byte of the slave that still comes belongs to an earlier exchange. RTU has no transaction
	 * identifier, so such a late reply can pass for the right one. */
	certain = true;
	for (size_t i = line->taken; i < line->count; i++) {
		certain = certain && line->own[i];
	}
	replied = false;
}

static uint64_t until_line_is_free(void)
{
	return sim.line_free_us > sim.now_us && sim.line_free_us != OMNIMODBUS_NEVER
		       ? sim.line_free_us - sim.now_us
		       : 0U;
}

/* The right reply to the last request, with the number of the request as its data. Changed says
 * which byte is damaged; 0 for none. */
static void send_reply(uint8_t unit, uint8_t changed, uint64_t gap_us)
{
	const struct omnimodbus_access access = {.context = &server};
	uint8_t number = (uint8_t)sim.frames;
	uint8_t reply[OMNIMODBUS_RTU_FRAME_MAX];
	size_t length;

	if (request_length == 0U || sim.count + sizeof(reply) > LINE_BYTES || !sim.connected) {
		return;
	}
	server.registers[0][0] = number;
	server.registers[1][0] = number;
	for (unsigned int i = 0U; i < 8U; i++) {
		server.bits[0][i] = (number >> i) & 1U;
		server.bits[1][i] = (number >> i) & 1U;
	}
	server.server_id = &number;
	server.server_id_length = 1U;
	length = omnimodbus_server_reply(&fake_callbacks, &access, &request_frame[1],
					 request_length - 3U, &reply[1], OMNIMODBUS_PDU_MAX);
	length = omnimodbus_rtu_frame_finish(reply, sizeof(reply), unit, UINT8_MAX, length);
	if (length == 0U) {
		return;
	}
	if (changed != 0U) {
		reply[changed % length] ^= changed;
	}
	certain = certain && !replied && changed == 0U && unit == UNIT;
	replied = true;
	sim_peer_sends(&sim, reply, length, until_line_is_free(), gap_us);
}

static void next_event(const uint8_t **data, size_t *size)
{
	uint8_t event = take_byte(data, size);
	uint8_t value = take_byte(data, size);

	switch (event % 11U) {
	case 0:
		sim.now_us += value * (uint64_t)MS;
		break;
	case 1:
		certain = false;
		for (; value > 0U && *size > 0U && sim.count < LINE_BYTES; value--) {
			uint8_t byte = take_byte(data, size);

			sim_peer_sends(&sim, &byte, 1U, 0U, 0U);
		}
		break;
	case 2:
	case 3:
		send_reply(UNIT, 0U, value * 100U);
		break;
	case 4:
		send_reply(UNIT, value, 0U);
		break;
	case 5:
		send_reply(value, 0U, 0U);
		break;
	case 6:
		sim.receive_max = 1U + value % 16U;
		sim.send_max = 1U + value / 16U;
		break;
	case 7:
		sim.sent_late_us = value * 200U;
		break;
	case 8:
		if (sim.count > sim.taken) {
			certain = false;
			sim.damaged[sim.taken + value % (sim.count - sim.taken)] = true;
		}
		break;
	case 9:
		if (value > 200U) {
			sim.receive_error = OMNIMODBUS_ERROR_SYSTEM;
		} else if (value > 150U) {
			sim.line_free_us = OMNIMODBUS_NEVER;
		}
		break;
	default:
		sim_wait(&sim, sim.now_us + value * (uint64_t)MS);
		break;
	}
}

struct results {
	uint16_t registers[2];
	uint8_t bits[1];
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t reply_length;
};
static const struct results untouched = {{0x7777U, 0x7777U}, {0x77U}, {0x77U, 0x77U}, 0x7777U};

/* The number that send_reply() put into the reply, or 0 if replies of this code have no data. */
static uint16_t number_in(uint8_t function, const struct results *results)
{
	switch (function) {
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
	const uint8_t function = functions[kind % sizeof(functions)];
	const bool write = function >= OMNIMODBUS_WRITE_SINGLE_COIL &&
			   function <= OMNIMODBUS_WRITE_MULTIPLE_REGISTERS;
	struct results results = untouched;
	struct omnimodbus_request request = {
		.unit = write && kind >= 128U ? OMNIMODBUS_RTU_BROADCAST : UNIT,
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
	const unsigned int frames = sim.frames;
	uint64_t silent_since = sim.now_us;
	enum omnimodbus_result result = OMNIMODBUS_PENDING;

	if (kind >= 240U && request.unit == UNIT) {
		request.raw = raw;
		request.raw_length = sizeof(raw);
	}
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
	/* The bytes that the slave sent earlier may still come for a while. */
	for (size_t i = sim.count; i > 0U; i--) {
		/* The echo of a byte that is stuck in the driver never comes. */
		if (sim.times[i - 1U] != OMNIMODBUS_NEVER) {
			silent_since = sim.times[i - 1U] > silent_since ? sim.times[i - 1U]
									: silent_since;
			break;
		}
	}
	REQUIRE(sim.now_us <= silent_since + (settings->retries + 1U) * (uint64_t)TRY_MAX_US);
	REQUIRE(sim.frames - frames <= settings->retries + 1U);
	not_before_us = 0U;
	if (result == OMNIMODBUS_OK) {
		uint16_t number = number_in(function, &results);

		REQUIRE(request.raw != NULL || !certain || number == 0U || number == sim.frames);
	} else if (request.raw == NULL) {
		REQUIRE(memcmp(&results, &untouched, sizeof(results)) == 0);
	}
	if (sim.connected && sim.line_free_us != OMNIMODBUS_NEVER && request.unit == UNIT &&
	    (result == OMNIMODBUS_ERROR_CHECKSUM || result == OMNIMODBUS_ERROR_MALFORMED ||
	     result == OMNIMODBUS_ERROR_LINE || result == OMNIMODBUS_ERROR_FUNCTION_MISMATCH)) {
		not_before_us = sim.line_free_us + REPLY_US;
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
		.reply_ms = REPLY_US / MS,
	};

	sim_init_line(&sim);
	sim.on_request = keep_request;
	sim.echoes = (setup & 8U) != 0U;
	sim.transport.local_echo = (setup & 16U) != 0U;
	request_length = 0U;
	not_before_us = 0U;
	REQUIRE(omnimodbus_client_open(&client, &sim.transport, &settings) == OMNIMODBUS_OK);
	for (unsigned int i = 0U; i < REQUESTS; i++) {
		run_request(&client, &settings, &data, &size);
	}
	omnimodbus_client_close(&client);
	REQUIRE(check_failures == 0);
	return 0;
}
