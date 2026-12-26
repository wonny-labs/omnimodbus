/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The slave of a serial line on which anything can happen at any time, on the simulated transport.
 * Input: the settings, then one event before each step of the server. The slave may carry out only
 * what a slave with a perfect view of the line would: the last bytes on the line, whole, good and in
 * time. After the end of the input, it must answer a good request.
 */
#include "../fake_server.h"
#include "../sim_transport.h"
#include "fuzz.h"
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/server.h>

#define MS         1000U
#define STEPS_MAX  20000U
#define UNIT       5U
#define LINE_BYTES (SIM_BYTES / 3U) /* leaves space for the echoes */
#define CHARACTER  (sim.transport.character_us)
#define SILENCE    (sim.transport.silence_us)
#define GAP        (sim.transport.piece_gap_us)
#define AGE        (100U * (uint64_t)MS)
#define REPLY      (300U * (uint64_t)MS)

static struct sim sim;
static struct fake_server data_of_server;
static struct omnimodbus_server_connection connection;
static struct {
	bool held;
	unsigned int requests; /* in this step */
	uint64_t arrived_us;   /* the last byte of the last request */
	uint64_t busy_us;      /* how long the callbacks take */
	uint64_t answered_us;  /* when they were done */
	uint8_t unit;
	uint8_t function;
} last;
static size_t looked_up; /* the bytes of the line whose arrival is known */
static uint64_t arrival_us;

/* When the last byte that the slave has taken came in. A byte behind another one cannot come first. */
static uint64_t last_arrival(void)
{
	for (; looked_up < sim.taken; looked_up++) {
		if (sim.times[looked_up] > arrival_us) {
			arrival_us = sim.times[looked_up];
		}
	}
	return arrival_us;
}

static void begin_request(void *context)
{
	REQUIRE(context == &data_of_server && !last.held);
	last.held = true;
	last.requests++;
	sim.now_us += last.busy_us;
}

static void end_request(void *context)
{
	REQUIRE(context == &data_of_server && last.held);
	last.held = false;
	last.answered_us = sim.now_us;
}

static void check_trace(void *context, const struct omnimodbus_trace_event *event)
{
	(void)context;
	REQUIRE(event->channel == 0U);
	REQUIRE(event->length > 0U && event->length <= OMNIMODBUS_RTU_FRAME_MAX + 8U);
	REQUIRE(!event->sent || event->result == OMNIMODBUS_OK);
	if (event->sent || event->result != OMNIMODBUS_OK) {
		return;
	}
	/* A request that is carried out. */
	REQUIRE(event->length <= sim.taken);
	for (size_t i = 0U; i < event->length; i++) {
		size_t place = sim.taken - event->length + i;

		REQUIRE(sim.bytes[place] == event->data[i]);
		REQUIRE(!sim.damaged[place] && !sim.own[place]);
	}
	REQUIRE(event->data[0] == UNIT || event->data[0] == OMNIMODBUS_RTU_BROADCAST);
	/* The line is silent behind it. */
	REQUIRE(sim.taken == sim.count || sim.times[sim.taken] > sim.now_us);
	REQUIRE(sim.now_us >= last_arrival() + SILENCE);
	last.arrived_us = last_arrival();
	REQUIRE(sim.now_us <= last.arrived_us + AGE);
	last.unit = event->data[0];
	last.function = event->data[1];
}

static void check_reply(struct sim *line, const uint8_t *frame, size_t length)
{
	const uint8_t *pdu;
	size_t pdu_length;

	/* The driver has not taken the end of it after the limit. */
	REQUIRE(line->now_us < last.answered_us + REPLY + length * CHARACTER);
	REQUIRE(omnimodbus_rtu_reply_check(frame, length, UNIT, &pdu, &pdu_length) ==
		OMNIMODBUS_OK);
	REQUIRE(last.unit == UNIT);
	REQUIRE((pdu[0] & 0x7FU) == (last.function & 0x7FU));
}

/* A frame with a good checksum: a request or anything else. */
static void send_frame(uint8_t kind, uint8_t value, const uint8_t **data, size_t *size)
{
	static const uint8_t functions[] = {1U, 2U, 3U, 4U, 5U, 6U, 15U, 16U, 17U, 22U, 23U, 0x41U};
	static const uint8_t units[] = {UNIT, UNIT, UNIT, OMNIMODBUS_RTU_BROADCAST, UNIT + 1U};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX] = {0};
	uint8_t *pdu = &frame[1];
	size_t length = 5U;

	if (sim.count + sizeof(frame) > LINE_BYTES) {
		return;
	}
	pdu[0] = functions[value % sizeof(functions)];
	pdu[2] = take_byte(data, size);
	pdu[4] = 1U;
	if (pdu[0] == 5U) {
		pdu[3] = 0xFFU;
		pdu[4] = 0U;
	} else if (pdu[0] == 15U || pdu[0] == 16U) {
		pdu[5] = pdu[0] == 15U ? 1U : 2U;
		length = 6U + pdu[5];
	} else if (pdu[0] == 17U) {
		length = 1U;
	} else if (pdu[0] == 22U) {
		length = 7U;
	} else if (pdu[0] == 23U) {
		pdu[8] = 1U;
		pdu[9] = 2U;
		length = 12U;
	} else if (kind >= 128U) {
		/* Any bytes behind the function code. */
		length = 1U + kind;
		for (size_t i = 1U; i < length; i++) {
			pdu[i] = take_byte(data, size);
		}
	}
	/* This also builds the frames that omnimodbus_rtu_frame_finish() refuses for a
	 * broadcast. */
	length = omnimodbus_rtu_frame_finish(frame, sizeof(frame),
					     units[value / 16U % sizeof(units)], UINT8_MAX, length);
	if (length > 0U) {
		sim_peer_sends(&sim, frame, length, 0U, kind % 4U == 0U ? kind * 100U : 0U);
	}
}

static void next_event(const uint8_t **data, size_t *size)
{
	uint8_t event = take_byte(data, size);
	uint8_t value = take_byte(data, size);

	switch (event % 16U) {
	case 0:
		sim.now_us += value * (uint64_t)MS;
		break;
	case 1:
		for (; value > 0U && *size > 0U && sim.count < LINE_BYTES; value--) {
			uint8_t byte = take_byte(data, size);

			sim_peer_sends(&sim, &byte, 1U, 0U, 0U);
		}
		break;
	case 2:
	case 3:
	case 4:
	case 5:
		send_frame(event, value, data, size);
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
			sim.damaged[sim.taken + value % (sim.count - sim.taken)] = true;
		}
		break;
	case 9:
		if (value > 250U) {
			sim.receive_error = OMNIMODBUS_ERROR_SYSTEM;
		} else if (value > 245U) {
			sim.send_error = OMNIMODBUS_ERROR_SYSTEM;
		} else if (value > 240U) {
			sim.line_free_us = OMNIMODBUS_NEVER;
		} else {
			/* This can be later than the limit for a reply. */
			sim.send_free_us = sim.now_us + value * 4U * (uint64_t)MS;
		}
		break;
	case 10:
		last.busy_us = value > 128U ? value * (uint64_t)MS : 0U;
		break;
	case 11:
	case 12:
		send_frame(1U, 5U, data, size); /* a write to this unit */
		break;
	default:
		/* Often long enough for the pause that brings the slave back into step. */
		sim_wait(&sim, sim.now_us + value * 200U);
		break;
	}
}

/* Returns false when the server has ended because of a fault of the port. */
static bool step(struct omnimodbus_server *server)
{
	const bool whole = sim.sent_count == sim.frame_start;
	const size_t sent = sim.sent_count;
	const unsigned int frames = sim.frames;
	enum omnimodbus_result result;

	last.requests = 0U;
	result = omnimodbus_server_step(server);
	REQUIRE(!last.held && last.requests <= 1U && sim.frames <= frames + 1U);
	if (whole && sim.sent_count > sent) {
		REQUIRE(sim.now_us <= last.arrived_us + AGE); /* the reply began in this step */
	}
	REQUIRE((result == OMNIMODBUS_OK) == sim.connected);
	if (result != OMNIMODBUS_OK) {
		REQUIRE(result == OMNIMODBUS_ERROR_SYSTEM || result == OMNIMODBUS_ERROR_TIMEOUT);
		REQUIRE(omnimodbus_server_step(server) == OMNIMODBUS_ERROR_CLOSED);
	}
	return result == OMNIMODBUS_OK;
}

/* Steps until the time, in which the server must find an end. */
static bool run_until(struct omnimodbus_server *server, uint64_t time_us)
{
	unsigned int steps = 0U;

	while (step(server)) {
		uint64_t next = sim_next_event(&sim, omnimodbus_server_deadline(server));

		if (sim.now_us >= time_us && next > sim.now_us) {
			return true;
		}
		REQUIRE(++steps < STEPS_MAX);
		sim_wait(&sim, next < time_us ? next : time_us);
	}
	return false;
}

static void open_line(struct omnimodbus_server *server, uint8_t setup)
{
	const struct omnimodbus_server_settings settings = {
		.callbacks = &fake_callbacks,
		.context = &data_of_server,
		.connections = &connection,
		.connection_count = 1U,
		.unit = UNIT,
		.request_age_ms = AGE / MS,
		.reply_ms = REPLY / MS,
		.begin = begin_request,
		.end = end_request,
		.trace = check_trace,
	};

	/* Without the setting, an echo of code 6 is a new request for ever. */
	sim.transport.local_echo = (setup & 3U) != 0U;
	sim.echoes = (setup & 3U) > 1U;
	sim.transport.knows_arrival = (setup & 4U) != 0U;
	last.busy_us = 0U;
	/* The bytes that an earlier close has discarded do not count. */
	looked_up = sim.taken;
	arrival_us = 0U;
	REQUIRE(omnimodbus_server_open(server, &sim.transport, &settings) == OMNIMODBUS_OK);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const uint8_t request[] = {0U, 0x06U, 0x00U, 0x21U, 0x00U, 0x00U, 0U, 0U};
	const uint8_t setup = take_byte(&data, &size);
	struct omnimodbus_server server = {0};
	uint8_t frame[sizeof(request)];
	unsigned int frames;
	bool good = true;

	sim_init_line(&sim);
	if ((setup & 8U) != 0U) {
		/* 1200 baud: also a short reply takes most of the age of a request. */
		sim.transport.character_us = 9167U;
		sim.transport.silence_us = 32084U;
		sim.transport.piece_gap_us = 32084U;
	}
	sim.on_request = check_reply;
	memset(&last, 0, sizeof(last));
	data_of_server.server_id = (const uint8_t *)"\x07\xFF";
	data_of_server.server_id_length = 2U;
	open_line(&server, setup);
	while (good && size > 0U) {
		next_event(&data, &size);
		good = step(&server);
	}

	/* The line comes to rest, with every fault gone but a driver that is stuck. */
	sim.receive_error = OMNIMODBUS_OK;
	sim.send_error = OMNIMODBUS_OK;
	sim.sent_late_us = 0U;
	sim.receive_max = SIM_BYTES;
	sim.send_max = SIM_BYTES;
	last.busy_us = 0U;
	for (size_t i = sim.taken; good && i < sim.count; i++) {
		sim.times[i] = sim.times[i] < sim.now_us ? sim.times[i] : sim.now_us;
	}
	good = good && run_until(&server, sim.now_us + 4U * (REPLY + 255U * CHARACTER));
	if (!good) {
		omnimodbus_server_close(&server);
		sim.send_free_us = 0U;
		open_line(&server, setup);
		REQUIRE(run_until(&server, sim.now_us + GAP));
	}
	REQUIRE(sim.taken == sim.count);
	frames = sim.frames;
	memcpy(frame, request, sizeof(frame));
	REQUIRE(omnimodbus_rtu_frame_finish(frame, sizeof(frame), UNIT, 247U, 5U) == sizeof(frame));
	sim_peer_sends(&sim, frame, sizeof(frame), 0U, CHARACTER);
	REQUIRE(run_until(&server, sim.now_us + 7U * CHARACTER + SILENCE));
	REQUIRE(sim.frames == frames + 1U);
	REQUIRE(memcmp(&sim.sent[sim.sent_count - sizeof(frame)], frame, sizeof(frame)) == 0);
	omnimodbus_server_close(&server);
	REQUIRE(!sim.connected && check_failures == 0);
	return 0;
}
