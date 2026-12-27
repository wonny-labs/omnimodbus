/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server as the slave of a serial line. server.c opens it and steps it here.
 */
#include "server_line.h"

#include <string.h>

#define REQUEST_AGE_MS 500U
/* How often to ask whether a reply has left, when it should have by its length. */
#define SENT_AGAIN_US  1000U
/* How often one step receives; together more than the longest frame. */
#define LINE_ROUNDS    300U

/* The line is quiet, or its bytes belong to nobody. */
static void begin_receiving_line(struct omb_server_connection *connection)
{
	connection->phase = RECEIVING;
	connection->line_length = 0U;
}

void omb_server_line_begin(const struct omb_server *server)
{
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	const uint64_t time_us = now_us(server);

	begin_receiving_line(connection);
	connection->out_of_step = true;
	connection->last_byte_us = time_us;
	connection->looked_us = time_us;
	connection->arrived_after_us = time_us;
	connection->deadline_us = AT_ONCE;
}

static void trace_line(const struct omb_server *server, enum omb_result result, size_t length)
{
	if (length > 0U) {
		omb_server_trace(server, LINE, false, result,
				 server->settings.connections[LINE].input.line, length);
	}
}

enum omb_result omb_server_line_end(const struct omb_server *server, enum omb_result reason)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[LINE];

	if (connection->phase == RECEIVING) {
		trace_line(server, reason, connection->line_length);
	}
	transport->ops->close(transport->context, LINE);
	connection->phase = FREE;
	return reason;
}

/* Drops the received bytes, and everything up to the next pause, because nobody knows where the next
 * frame starts. */
static void drop_until_pause(const struct omb_server *server, enum omb_result reason, size_t length)
{
	struct omb_server_connection *connection = &server->settings.connections[LINE];

	trace_line(server, reason, length);
	connection->line_length = 0U;
	connection->out_of_step = true;
}

/* Whether the last byte of the request can have come in too long ago. */
static bool is_too_old(const struct omb_server *server)
{
	const struct omb_server_settings *settings = &server->settings;

	return now_us(server) > after(settings->connections[LINE].arrived_after_us,
				      settings->request_age_ms, REQUEST_AGE_MS);
}

/* Carries out a request from the line and begins to reply. */
static void answer_line(const struct omb_server *server, const struct omb_rtu_request *request)
{
	const struct omb_server_settings *settings = &server->settings;
	struct omb_server_connection *connection = &settings->connections[LINE];
	const struct omb_access access = {.context = settings->context, .unit = request->unit};
	const bool old = is_too_old(server);
	size_t length;

	omb_server_trace(server, LINE, false, old ? OMB_ERROR_TIMEOUT : OMB_OK,
			 request->pdu - OMB_RTU_HEADER_LENGTH,
			 OMB_RTU_HEADER_LENGTH + request->pdu_length + OMB_RTU_CRC_LENGTH);
	if (old) {
		return;
	}
	length = omb_server_carry_out(settings, &access, request->pdu, request->pdu_length,
				      &connection->reply[OMB_RTU_HEADER_LENGTH]);
	/* No slave replies to a broadcast (MSL 2.1). */
	if (request->unit == OMB_RTU_BROADCAST) {
		return;
	}
	/* omb_server_open() has checked the unit. */
	connection->reply_length = omb_rtu_frame_finish(
		connection->reply, sizeof(connection->reply), settings->unit, UINT8_MAX, length);
	connection->sent = 0U;
	connection->left_us = 0U;
	connection->limit_us = after(now_us(server), settings->send_ms, SEND_MS) +
			       (uint64_t)connection->reply_length * server->transport->character_us;
	connection->phase = REPLYING;
}

/* Takes the frames out of the received bytes, and answers the request for this unit. */
static void take_frames(const struct omb_server *server, enum omb_rtu_line line)
{
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	uint8_t *bytes = connection->input.line;
	struct omb_rtu_request request;
	size_t used;
	enum omb_result result = omb_rtu_next_request(bytes, connection->line_length, line,
						      server->settings.unit, &used, &request);

	if (result == OMB_OK) {
		trace_line(server, OMB_ERROR_UNIT_MISMATCH,
			   (size_t)(request.pdu - bytes) - OMB_RTU_HEADER_LENGTH);
		answer_line(server, &request);
	} else if (result == OMB_PENDING) {
		trace_line(server, OMB_ERROR_UNIT_MISMATCH, used);
	} else if (line == OMB_RTU_PAUSED) {
		/* The next byte starts a new frame. */
		trace_line(server, result, used);
	} else {
		drop_until_pause(server, result, used);
		return;
	}
	connection->line_length -= used;
	memmove(bytes, &bytes[used], connection->line_length);
}

/* The line has been silent for so long after the last byte. */
static enum omb_rtu_line state_of_line(const struct omb_transport *transport, uint64_t silent_us)
{
	if (silent_us >= transport->piece_gap_us) {
		return OMB_RTU_PAUSED;
	}
	return silent_us >= transport->silence_us ? OMB_RTU_SILENT : OMB_RTU_ACTIVE;
}

/* When to look at the line again, after nothing was there. */
static uint64_t next_look(const struct omb_server *server, enum omb_rtu_line line)
{
	const struct omb_transport *transport = server->transport;
	const struct omb_server_settings *settings = &server->settings;
	const struct omb_server_connection *connection = &settings->connections[LINE];
	uint64_t look_us = OMB_NEVER;

	if (!transport->knows_arrival) {
		/* Only this look bounds the age of the next bytes. */
		look_us = connection->looked_us +
			  (after(0U, settings->request_age_ms, REQUEST_AGE_MS) + 1U) / 2U;
	}
	if (connection->out_of_step || (connection->line_length > 0U && line == OMB_RTU_SILENT)) {
		look_us = earlier(look_us, connection->last_byte_us + transport->piece_gap_us);
	} else if (connection->line_length > 0U) {
		look_us = earlier(look_us, connection->last_byte_us + transport->silence_us);
	}
	return look_us;
}

/* Receives once. *time_us is the time before the call: what the call does not return came later. */
static enum omb_result look_at_line(const struct omb_server *server, uint8_t *bytes, size_t size,
				    struct omb_received *received, uint64_t *time_us)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	enum omb_result result;

	*time_us = now_us(server);
	*received = (struct omb_received){0};
	result = transport->ops->receive(transport->context, LINE, bytes, size, received);
	if (result != OMB_OK) {
		return result;
	}
	if (received->count > 0U || received->damaged) {
		connection->last_byte_us = received->last_byte_us;
		connection->arrived_after_us =
			transport->knows_arrival ? received->last_byte_us : connection->looked_us;
	} else {
		connection->looked_us = *time_us;
	}
	return OMB_OK;
}

static enum omb_result step_receiving_line(const struct omb_server *server)
{
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	uint8_t *bytes = connection->input.line;
	enum omb_rtu_line line;
	uint64_t time_us;

	for (unsigned int rounds = 0U;; rounds++) {
		struct omb_received received;
		enum omb_result result =
			look_at_line(server, &bytes[connection->line_length],
				     sizeof(connection->input.line) - connection->line_length,
				     &received, &time_us);

		if (result != OMB_OK) {
			return omb_server_line_end(server, result);
		}
		if (received.count == 0U && !received.damaged) {
			break;
		}
		connection->line_length += received.count;
		if (connection->out_of_step) {
			drop_until_pause(server, OMB_ERROR_CHECKSUM, connection->line_length);
		} else if (received.damaged) {
			drop_until_pause(server, OMB_ERROR_LINE, connection->line_length);
		} else {
			take_frames(server, OMB_RTU_ACTIVE);
		}
		if (rounds + 1U == LINE_ROUNDS) {
			connection->deadline_us = AT_ONCE;
			return OMB_OK;
		}
	}
	/* Nothing more had come at time_us. */
	line = state_of_line(server->transport, time_us > connection->last_byte_us
							? time_us - connection->last_byte_us
							: 0U);
	if (connection->out_of_step) {
		connection->out_of_step = line != OMB_RTU_PAUSED;
	} else if (connection->line_length > 0U && line != OMB_RTU_ACTIVE) {
		take_frames(server, line);
	}
	connection->deadline_us = next_look(server, line);
	return OMB_OK;
}

static enum omb_result step_replying_line(const struct omb_server *server)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	const uint64_t time_us = now_us(server);
	enum omb_result result;
	size_t count = 0U;

	if (connection->sent == 0U && is_too_old(server)) {
		/* The request was carried out, but a reply now could meet other traffic. */
		begin_receiving_line(connection);
		connection->deadline_us = AT_ONCE;
		return OMB_OK;
	}
	if (time_us >= connection->limit_us) {
		/* A part of the reply may be in the driver; closing discards it. What the driver
		 * would take now is behind a gap, and no frame any more. */
		return omb_server_line_end(server, OMB_ERROR_TIMEOUT);
	}
	if (transport->local_echo && connection->sent == 0U) {
		struct omb_received received = {0};

		/* What comes before the first byte of the reply is not its echo, but can be equal to
		 * it: the same request again. This does not change the age of the open request. */
		result = transport->ops->receive(transport->context, LINE, connection->input.line,
						 sizeof(connection->input.line), &received);
		if (result != OMB_OK) {
			return omb_server_line_end(server, result);
		}
		if (received.count > 0U || received.damaged) {
			trace_line(server, OMB_ERROR_UNIT_MISMATCH, received.count);
			/* If no reply follows, the rest of a frame can still come. */
			connection->out_of_step = true;
			connection->last_byte_us = received.last_byte_us;
			connection->deadline_us = AT_ONCE; /* there can be more */
			return OMB_OK;
		}
	}
	result =
		transport->ops->send(transport->context, LINE, &connection->reply[connection->sent],
				     connection->reply_length - connection->sent, &count);
	if (result != OMB_OK) {
		return omb_server_line_end(server, result);
	}
	if (count > 0U) {
		connection->out_of_step = false; /* the echo comes next */
		connection->sent += count;
		connection->left_us = later(connection->left_us, time_us) +
				      (uint64_t)count * transport->character_us;
	}
	connection->deadline_us =
		connection->sent == 0U
			? earlier(connection->limit_us,
				  after(connection->arrived_after_us,
					server->settings.request_age_ms, REQUEST_AGE_MS) +
					  1U)
			: connection->limit_us;
	if (connection->sent == connection->reply_length) {
		omb_server_trace(server, LINE, true, OMB_OK, connection->reply,
				 connection->reply_length);
		connection->phase = DRAINING;
		connection->line_length = 0U;
	}
	return OMB_OK;
}

/* Whether the server still waits for a part of the echo of its reply. */
static bool echo_is_open(const struct omb_server *server)
{
	const struct omb_server_connection *connection = &server->settings.connections[LINE];

	return server->transport->local_echo && !connection->out_of_step &&
	       connection->line_length < connection->reply_length;
}

/* Takes what is there of the echo, and no byte of what follows. A damaged or wrong echo sets
 * out_of_step. */
static enum omb_result take_echo(const struct omb_server *server)
{
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	uint8_t *bytes = connection->input.line;

	while (echo_is_open(server)) {
		struct omb_received received;
		uint64_t time_us;
		enum omb_result result = look_at_line(
			server, &bytes[connection->line_length],
			connection->reply_length - connection->line_length, &received, &time_us);

		if (result != OMB_OK) {
			return result;
		}
		if (received.count == 0U && !received.damaged) {
			break;
		}
		connection->line_length += received.count;
		if (received.damaged ||
		    memcmp(bytes, connection->reply, connection->line_length) != 0) {
			drop_until_pause(server, OMB_ERROR_LINE, connection->line_length);
		}
	}
	return OMB_OK;
}

/* The echo is taken while the reply still leaves, because the port may hold less than a frame. */
static enum omb_result step_draining_line(const struct omb_server *server)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	const uint64_t time_us = now_us(server);
	enum omb_result result = take_echo(server);

	if (result != OMB_OK) {
		return omb_server_line_end(server, result);
	}
	if (time_us >= connection->limit_us) {
		return omb_server_line_end(server, OMB_ERROR_TIMEOUT);
	}
	if (!transport->ops->sent(transport->context, LINE)) {
		connection->deadline_us =
			earlier(connection->limit_us, time_us < connection->left_us
							      ? connection->left_us
							      : time_us + SENT_AGAIN_US);
		return OMB_OK;
	}
	/* looked_us stays: what is there now can have come at any time since the last look. */
	connection->last_byte_us = time_us;
	connection->phase = ECHOING;
	return OMB_OK;
}

/* Waits for the rest of the echo, if there is one. */
static enum omb_result step_echoing_line(const struct omb_server *server)
{
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	const uint64_t time_us = now_us(server);
	enum omb_result result = take_echo(server);

	if (result != OMB_OK) {
		return omb_server_line_end(server, result);
	}
	if (echo_is_open(server)) {
		const uint64_t end_us = connection->last_byte_us + server->transport->piece_gap_us;

		if (time_us < end_us) {
			connection->deadline_us = end_us;
			return OMB_OK;
		}
		/* The line does not echo, or a part was lost. After this pause, the next byte starts a
		 * new frame. */
		trace_line(server, OMB_ERROR_LINE, connection->line_length);
	}
	begin_receiving_line(connection);
	connection->deadline_us = AT_ONCE;
	return OMB_OK;
}

enum omb_result omb_server_line_step(const struct omb_server *server)
{
	const struct omb_server_connection *connection = &server->settings.connections[LINE];
	enum omb_result result = OMB_OK;

	if (connection->phase == FREE) {
		return OMB_ERROR_CLOSED;
	}
	if (connection->phase == RECEIVING) {
		result = step_receiving_line(server);
	}
	if (connection->phase == REPLYING) {
		result = step_replying_line(server);
	}
	if (connection->phase == DRAINING) {
		result = step_draining_line(server);
	}
	if (connection->phase == ECHOING) {
		result = step_echoing_line(server);
	}
	if (connection->phase == REPLYING) {
		want(server, LINE, OMB_WANT_SEND);
	} else if (connection->phase != FREE) {
		/* While a reply leaves, all but its echo stays in the system. */
		want(server, LINE,
		     connection->phase == DRAINING && !echo_is_open(server) ? 0U
									    : OMB_WANT_RECEIVE);
	}
	return result;
}

bool omb_server_line_accepts(const struct omb_server_settings *settings)
{
	const uint8_t max = settings->unit_max != 0U ? settings->unit_max : OMB_RTU_UNIT_MAX;

	return settings->unit != OMB_RTU_BROADCAST && settings->unit <= max;
}
