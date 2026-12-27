/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server, on TCP or as the slave of a serial line; the header states the contract.
 *
 * Each connection receives one request, answers it and sends the whole reply before it receives
 * again. So a connection needs one buffer for each direction, and the requests behind the first
 * wait in the system. The index of a connection is its channel. A serial line is one connection, and
 * the functions with "line" in their name serve it.
 */
#include <omnimodbus/server.h>

#include <string.h>

#define WHOLE_MESSAGE_MS 5000U
#define SEND_MS          5000U
#define REPLACE_IDLE_MS  60000U
#define REQUEST_AGE_MS   500U

/* The channel and the index of the connection of a serial line. */
#define LINE 0U
/* How often to ask a serial line whether a reply has left, when it should have by its length. */
#define SENT_AGAIN_US 1000U
/* How often one step receives from a serial line; together more than the longest frame. */
#define LINE_ROUNDS   300U

/* How long to leave new clients waiting when the system has no descriptor or memory for them. */
#define PAUSE_MIN_MS 100U
#define PAUSE_MAX_MS 1000U

enum phase {
	FREE, /* no client, or the serial port is closed */
	RECEIVING,
	REPLYING,
	LEAVING, /* serial line: the driver has the whole reply and still sends it */
	ECHOING, /* serial line: the line returns the reply */
};

/* The deadline of something that is left to do: step at once. */
#define AT_ONCE 0U

static uint64_t now_us(const struct omb_server *server)
{
	return server->transport->ops->now_us(server->transport->context);
}

static uint64_t after(uint64_t start_us, uint32_t ms, uint32_t default_ms)
{
	return start_us + (uint64_t)(ms != 0U ? ms : default_ms) * 1000U;
}

static uint64_t earlier(uint64_t a_us, uint64_t b_us)
{
	return a_us < b_us ? a_us : b_us;
}

static uint64_t later(uint64_t a_us, uint64_t b_us)
{
	return a_us > b_us ? a_us : b_us;
}

static bool is_serial(const struct omb_transport *transport)
{
	return transport->framing == OMB_FRAMING_RTU;
}

static void want(const struct omb_server *server, size_t channel, unsigned int events)
{
	server->transport->ops->want(server->transport->context, channel, events);
}

static void trace(const struct omb_server *server, size_t channel, bool sent,
		  enum omb_result result, const uint8_t *data, size_t length)
{
	struct omb_trace_event event;

	if (server->settings.trace == NULL) {
		return;
	}
	event = (struct omb_trace_event){
		.time_us = now_us(server),
		.channel = channel,
		.sent = sent,
		.result = result,
		.data = data,
		.length = length,
	};
	server->settings.trace(server->settings.trace_context, &event);
}

/* The connection waits for the first byte of a request. */
static void begin_idle(const struct omb_server *server,
		       struct omb_server_connection *connection)
{
	connection->phase = RECEIVING;
	connection->in_message = false;
	connection->idle_since_us = now_us(server);
	connection->deadline_us =
		server->settings.idle_ms == 0U
			? OMB_NEVER
			: after(connection->idle_since_us, server->settings.idle_ms, 0U);
}

/* Closes a connection and drops what it has of a request. */
static void end_connection(const struct omb_server *server, size_t channel,
			   enum omb_result reason)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[channel];

	if (connection->in_message) {
		trace(server, channel, false, reason, connection->input.decoder.buffer,
		      connection->input.decoder.length);
	}
	transport->ops->close(transport->context, channel);
	connection->phase = FREE;
	connection->in_message = false;
	if (server->settings.closed != NULL) {
		server->settings.closed(server->settings.context, &connection->peer, reason);
	}
}

/* Receives up to the end of one frame. frame->pdu is NULL when the frame needs more bytes. */
static enum omb_result receive_frame(const struct omb_server *server, size_t channel,
				     uint64_t time_us, struct omb_tcp_frame *frame)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[channel];
	uint8_t bytes[OMB_TCP_FRAME_MAX];
	enum omb_result result;

	*frame = (struct omb_tcp_frame){0};
	do {
		struct omb_received received = {0};
		const uint8_t *data = bytes;
		size_t length;

		/* Never asks for a byte of the next frame, so that it stays in the system. */
		result = transport->ops->receive(
			transport->context, channel, bytes,
			omb_tcp_decoder_missing(&connection->input.decoder), &received);
		if (result != OMB_OK || received.count == 0U) {
			return result;
		}
		if (!connection->in_message) {
			connection->in_message = true;
			connection->message_start_us = time_us;
		}
		connection->last_byte_us = time_us;
		length = received.count;
		result = omb_tcp_decode(&connection->input.decoder, &data, &length, frame);
	} while (result == OMB_OK && frame->pdu == NULL);
	return result;
}

/* Carries out a request under the lock of the application. Returns the length of the reply PDU, for
 * which there are OMB_PDU_MAX bytes. */
static size_t carry_out(const struct omb_server_settings *settings,
			const struct omb_access *access, const uint8_t *request,
			size_t request_length, uint8_t *reply)
{
	size_t length;

	if (settings->begin != NULL) {
		settings->begin(settings->context);
	}
	length = omb_pdu_answer(settings->callbacks, access, request, request_length,
				reply, OMB_PDU_MAX);
	if (settings->end != NULL) {
		settings->end(settings->context);
	}
	return length;
}

/* Carries out a request and begins to reply. */
static void answer(const struct omb_server *server, size_t channel,
		   const struct omb_tcp_frame *request)
{
	const struct omb_server_settings *settings = &server->settings;
	struct omb_server_connection *connection = &settings->connections[channel];
	const struct omb_access access = {
		.context = settings->context,
		.unit = request->unit,
		.peer = &connection->peer,
	};
	size_t length;

	connection->in_message = false;
	/* The decoder keeps the whole frame together. */
	trace(server, channel, false, OMB_OK, connection->input.decoder.buffer,
	      connection->input.decoder.length);
	length = carry_out(settings, &access, request->pdu, request->pdu_length,
			   &connection->reply[OMB_TCP_HEADER_LENGTH]);
	connection->reply_length =
		omb_tcp_frame_finish(connection->reply, sizeof(connection->reply),
				     request->transaction, request->unit, length);
	connection->sent = 0U;
	connection->phase = REPLYING;
	/* The callbacks may have taken long, and that is not the client's time. */
	connection->deadline_us = after(now_us(server), settings->send_ms, SEND_MS);
}

/* When the message that has begun must end or go on. */
static uint64_t message_deadline(const struct omb_server_settings *settings,
				 const struct omb_server_connection *connection)
{
	uint64_t whole = after(connection->message_start_us, settings->whole_message_ms,
			       WHOLE_MESSAGE_MS);
	uint64_t gap = after(connection->last_byte_us, settings->byte_gap_ms, 0U);

	return settings->byte_gap_ms != 0U && gap < whole ? gap : whole;
}

/* Each of the next two goes on with one phase. What has happened counts before the time: a program
 * may step late. */

static void step_receiving(const struct omb_server *server, size_t channel)
{
	struct omb_server_connection *connection = &server->settings.connections[channel];
	uint64_t time_us = now_us(server);
	struct omb_tcp_frame request;
	enum omb_result result = receive_frame(server, channel, time_us, &request);

	if (result != OMB_OK) {
		/* After a broken header, nobody knows where the next request starts. */
		end_connection(server, channel, result);
		return;
	}
	if (request.pdu != NULL) {
		answer(server, channel, &request);
		return;
	}
	if (connection->in_message) {
		connection->deadline_us = message_deadline(&server->settings, connection);
	}
	if (time_us >= connection->deadline_us) {
		end_connection(server, channel, OMB_ERROR_TIMEOUT);
	}
}

static void step_replying(const struct omb_server *server, size_t channel)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[channel];
	size_t count = 0U;
	enum omb_result result = transport->ops->send(
		transport->context, channel, &connection->reply[connection->sent],
		connection->reply_length - connection->sent, &count);

	if (result != OMB_OK) {
		end_connection(server, channel, result);
		return;
	}
	connection->sent += count;
	if (connection->sent == connection->reply_length) {
		trace(server, channel, true, OMB_OK, connection->reply,
		      connection->reply_length);
		begin_idle(server, connection);
	} else if (now_us(server) >= connection->deadline_us) {
		end_connection(server, channel, OMB_ERROR_TIMEOUT);
	}
}

static void step_connection(const struct omb_server *server, size_t channel)
{
	const struct omb_server_connection *connection =
		&server->settings.connections[channel];

	if (connection->phase == RECEIVING) {
		step_receiving(server, channel);
	}
	if (connection->phase == REPLYING) {
		step_replying(server, channel);
	}
	/* close() has already ended the wait for a connection that is free. */
	if (connection->phase != FREE) {
		want(server, channel,
		     connection->phase == RECEIVING ? OMB_WANT_RECEIVE
						    : OMB_WANT_SEND);
	}
}

/* Finds a place for a new client, and closes the connection that was idle longest if there is no
 * other (MTG 4.2.1). Returns connection_count when no place can be had. */
static size_t find_place(const struct omb_server *server)
{
	const struct omb_server_settings *settings = &server->settings;
	const size_t none = settings->connection_count;
	uint64_t time_us = now_us(server);
	size_t oldest = none;

	for (size_t i = 0U; i < settings->connection_count; i++) {
		const struct omb_server_connection *connection = &settings->connections[i];

		if (connection->phase == FREE) {
			return i;
		}
		/* In the middle of a request or a reply it is not idle. */
		if (connection->phase == RECEIVING && !connection->in_message &&
		    time_us >= after(connection->idle_since_us, settings->replace_idle_ms,
				     REPLACE_IDLE_MS) &&
		    (oldest == none ||
		     connection->idle_since_us < settings->connections[oldest].idle_since_us)) {
			oldest = i;
		}
	}
	if (oldest != none) {
		end_connection(server, oldest, OMB_ERROR_TIMEOUT);
	}
	return oldest;
}

/* Gives a new client its place, or refuses it. */
static void place_client(const struct omb_server *server,
			 const struct omb_peer_address *peer)
{
	const struct omb_transport *transport = server->transport;
	const struct omb_server_settings *settings = &server->settings;
	struct omb_server_connection *connection;
	size_t channel = settings->connection_count;

	if (settings->accept == NULL || settings->accept(settings->context, peer)) {
		channel = find_place(server);
	}
	if (channel == settings->connection_count) {
		transport->ops->reject(transport->context);
		return;
	}
	transport->ops->assign(transport->context, channel);
	connection = &settings->connections[channel];
	connection->peer = *peer;
	connection->input.decoder = (struct omb_tcp_decoder){0};
	begin_idle(server, connection);
	want(server, channel, OMB_WANT_RECEIVE);
}

/* The serial line */

/* The line is quiet, or its bytes belong to nobody. */
static void begin_receiving_line(struct omb_server_connection *connection)
{
	connection->phase = RECEIVING;
	connection->line_length = 0U;
}

/* The port has opened. The slave can be inside a frame, so it waits for a pause. */
static void begin_line(const struct omb_server *server)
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

static void trace_line(const struct omb_server *server, enum omb_result result,
		       size_t length)
{
	if (length > 0U) {
		trace(server, LINE, false, result, server->settings.connections[LINE].input.line,
		      length);
	}
}

/* Closes the port, because of a fault or because the server ends. */
static enum omb_result end_line(const struct omb_server *server,
				enum omb_result reason)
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
static void lose_step(const struct omb_server *server, enum omb_result reason,
		      size_t length)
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
static void answer_line(const struct omb_server *server,
			const struct omb_rtu_request *request)
{
	const struct omb_server_settings *settings = &server->settings;
	struct omb_server_connection *connection = &settings->connections[LINE];
	const struct omb_access access = {.context = settings->context,
					  .unit = request->unit};
	const bool old = is_too_old(server);
	size_t length;

	trace(server, LINE, false, old ? OMB_ERROR_TIMEOUT : OMB_OK,
	      request->pdu - OMB_RTU_HEADER_LENGTH,
	      OMB_RTU_HEADER_LENGTH + request->pdu_length + OMB_RTU_CRC_LENGTH);
	if (old) {
		return;
	}
	length = carry_out(settings, &access, request->pdu, request->pdu_length,
			   &connection->reply[OMB_RTU_HEADER_LENGTH]);
	/* No slave replies to a broadcast (MSL 2.1). */
	if (request->unit == OMB_RTU_BROADCAST) {
		return;
	}
	/* omb_server_open() has checked the unit. */
	connection->reply_length =
		omb_rtu_frame_finish(connection->reply, sizeof(connection->reply),
				     settings->unit, UINT8_MAX, length);
	connection->sent = 0U;
	connection->left_us = 0U;
	connection->limit_us =
		after(now_us(server), settings->send_ms, SEND_MS) +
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
	enum omb_result result = omb_rtu_next_request(
		bytes, connection->line_length, line, server->settings.unit, &used, &request);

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
		lose_step(server, result, used);
		return;
	}
	connection->line_length -= used;
	memmove(bytes, &bytes[used], connection->line_length);
}

/* The line has been silent for so long after the last byte. */
static enum omb_rtu_line state_of_line(const struct omb_transport *transport,
				       uint64_t silent_us)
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
	if (connection->out_of_step ||
	    (connection->line_length > 0U && line == OMB_RTU_SILENT)) {
		look_us = earlier(look_us, connection->last_byte_us + transport->piece_gap_us);
	} else if (connection->line_length > 0U) {
		look_us = earlier(look_us, connection->last_byte_us + transport->silence_us);
	}
	return look_us;
}

/* Receives once. *time_us is the time before the call: what the call does not return came later. */
static enum omb_result look_at_line(const struct omb_server *server, uint8_t *bytes,
				    size_t size, struct omb_received *received,
				    uint64_t *time_us)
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
		connection->arrived_after_us = transport->knows_arrival ? received->last_byte_us
									: connection->looked_us;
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
			return end_line(server, result);
		}
		if (received.count == 0U && !received.damaged) {
			break;
		}
		connection->line_length += received.count;
		if (connection->out_of_step) {
			lose_step(server, OMB_ERROR_CHECKSUM, connection->line_length);
		} else if (received.damaged) {
			lose_step(server, OMB_ERROR_LINE, connection->line_length);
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
		return end_line(server, OMB_ERROR_TIMEOUT);
	}
	if (transport->local_echo && connection->sent == 0U) {
		struct omb_received received = {0};

		/* What comes before the first byte of the reply is not its echo, but can be equal to
		 * it: the same request again. This does not change the age of the open request. */
		result = transport->ops->receive(transport->context, LINE, connection->input.line,
						 sizeof(connection->input.line), &received);
		if (result != OMB_OK) {
			return end_line(server, result);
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
	result = transport->ops->send(transport->context, LINE, &connection->reply[connection->sent],
				      connection->reply_length - connection->sent, &count);
	if (result != OMB_OK) {
		return end_line(server, result);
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
		trace(server, LINE, true, OMB_OK, connection->reply,
		      connection->reply_length);
		connection->phase = LEAVING;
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
			lose_step(server, OMB_ERROR_LINE, connection->line_length);
		}
	}
	return OMB_OK;
}

/* The echo is taken while the reply still leaves, because the port may hold less than a frame. */
static enum omb_result step_leaving_line(const struct omb_server *server)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[LINE];
	const uint64_t time_us = now_us(server);
	enum omb_result result = take_echo(server);

	if (result != OMB_OK) {
		return end_line(server, result);
	}
	if (time_us >= connection->limit_us) {
		return end_line(server, OMB_ERROR_TIMEOUT);
	}
	if (!transport->ops->sent(transport->context, LINE)) {
		connection->deadline_us = earlier(
			connection->limit_us, time_us < connection->left_us ? connection->left_us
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
		return end_line(server, result);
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

/* At most one request: after RECEIVING, the phases only go forward to the next RECEIVING. */
static enum omb_result step_line(const struct omb_server *server)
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
	if (connection->phase == LEAVING) {
		result = step_leaving_line(server);
	}
	if (connection->phase == ECHOING) {
		result = step_echoing_line(server);
	}
	if (connection->phase == REPLYING) {
		want(server, LINE, OMB_WANT_SEND);
	} else if (connection->phase != FREE) {
		/* While a reply leaves, all but its echo stays in the system. */
		want(server, LINE,
		     connection->phase == LEAVING && !echo_is_open(server) ? 0U
									   : OMB_WANT_RECEIVE);
	}
	return result;
}

static bool unit_is_valid(const struct omb_server_settings *settings)
{
	const uint8_t max = settings->unit_max != 0U ? settings->unit_max : OMB_RTU_UNIT_MAX;

	return settings->unit != OMB_RTU_BROADCAST && settings->unit <= max;
}

/* Starts or goes on to listen, or to open the serial port. */
static enum omb_result step_opening(struct omb_server *server)
{
	const struct omb_transport *transport = server->transport;
	enum omb_result result = transport->ops->open(transport->context);

	server->listening = result == OMB_OK;
	if (result != OMB_OK && result != OMB_PENDING) {
		return result;
	}
	want(server, is_serial(transport) ? LINE : OMB_LISTENER, OMB_WANT_RECEIVE);
	if (is_serial(transport) && server->listening) {
		begin_line(server);
	}
	return OMB_OK;
}

/* Takes at most one new client. */
static enum omb_result step_listening(struct omb_server *server)
{
	const struct omb_transport *transport = server->transport;
	struct omb_peer_address peer = {0};
	enum omb_result result;

	if (server->pause_ms != 0U && now_us(server) < server->pause_end_us) {
		return OMB_OK;
	}
	result = transport->ops->accept(transport->context, &peer);
	if (result == OMB_ERROR_BUSY) {
		/* The client still waits in the system, and would end every wait at once. */
		server->pause_ms *= 2U;
		if (server->pause_ms < PAUSE_MIN_MS) {
			server->pause_ms = PAUSE_MIN_MS;
		} else if (server->pause_ms > PAUSE_MAX_MS) {
			server->pause_ms = PAUSE_MAX_MS;
		}
		server->pause_end_us = after(now_us(server), server->pause_ms, 0U);
		want(server, OMB_LISTENER, 0U);
		return OMB_OK;
	}
	server->pause_ms = 0U;
	want(server, OMB_LISTENER, OMB_WANT_RECEIVE);
	if (result == OMB_OK) {
		place_client(server, &peer);
	}
	return result == OMB_PENDING ? OMB_OK : result;
}

enum omb_result omb_server_open(struct omb_server *server,
				struct omb_transport *transport,
				const struct omb_server_settings *settings)
{
	enum omb_result result;

	if (server == NULL || transport == NULL || transport->ops == NULL || settings == NULL ||
	    settings->callbacks == NULL || settings->connections == NULL ||
	    settings->connection_count == 0U) {
		return OMB_ERROR_ARGUMENT;
	}
	/* An open server would lose its sockets or its port. */
	if (server->transport != NULL) {
		return OMB_ERROR_ALREADY_OPEN;
	}
	/* The port of another one can be closed after a failure, so that open() would not refuse. */
	if (transport->in_use) {
		return OMB_ERROR_ALREADY_OPEN;
	}
	if (is_serial(transport) ? !unit_is_valid(settings)
				 : transport->ops->accept == NULL ||
					   settings->connection_count > transport->channel_count) {
		return OMB_ERROR_ARGUMENT;
	}
	*server = (struct omb_server){.transport = transport, .settings = *settings};
	if (is_serial(transport)) {
		server->settings.connection_count = 1U;
	}
	result = step_opening(server);
	if (result != OMB_OK) {
		*server = (struct omb_server){0};
		return result;
	}
	transport->in_use = true;
	/* Not before: if the transport is open already, they may be in use. An open serial line is in
	 * use now. */
	for (size_t i = 0U; !is_serial(transport) && i < settings->connection_count; i++) {
		settings->connections[i].phase = FREE;
		settings->connections[i].in_message = false;
	}
	if (is_serial(transport) && !server->listening) {
		settings->connections[LINE].phase = FREE;
	}
	return OMB_OK;
}

void omb_server_close(struct omb_server *server)
{
	struct omb_transport *transport = server->transport;

	if (transport != NULL && is_serial(transport)) {
		/* While the port is opening, there is no connection yet. */
		if (!server->listening || server->settings.connections[LINE].phase != FREE) {
			(void)end_line(server, OMB_ERROR_CLOSED);
		}
	} else if (transport != NULL) {
		for (size_t i = 0U; i < server->settings.connection_count; i++) {
			if (server->settings.connections[i].phase != FREE) {
				end_connection(server, i, OMB_ERROR_CLOSED);
			}
		}
		transport->ops->close(transport->context, OMB_LISTENER);
	}
	if (transport != NULL) {
		transport->in_use = false;
	}
	*server = (struct omb_server){0};
}

enum omb_result omb_server_step(struct omb_server *server)
{
	size_t count = server->settings.connection_count;

	if (server->transport == NULL) {
		return OMB_ERROR_NOT_OPEN;
	}
	if (!server->listening) {
		return step_opening(server);
	}
	if (is_serial(server->transport)) {
		return step_line(server);
	}
	/* The connections come first: one with a request in the system is then not idle any more when
	 * a new client needs a place. */
	for (size_t i = 0U; i < count; i++) {
		step_connection(server, (server->first + i) % count);
	}
	server->first = (server->first + 1U) % count;
	return step_listening(server);
}

uint64_t omb_server_deadline(const struct omb_server *server)
{
	uint64_t deadline_us = server->pause_ms != 0U ? server->pause_end_us : OMB_NEVER;

	for (size_t i = 0U; i < server->settings.connection_count; i++) {
		const struct omb_server_connection *connection =
			&server->settings.connections[i];

		if (connection->phase != FREE && connection->deadline_us < deadline_us) {
			deadline_us = connection->deadline_us;
		}
	}
	if (server->transport != NULL && server->transport->step_us != 0U) {
		deadline_us = earlier(deadline_us, server->transport->step_us);
	}
	return deadline_us;
}

const struct omb_peer_address *omb_server_peer(const struct omb_server *server, size_t channel)
{
	if (channel >= server->settings.connection_count || is_serial(server->transport) ||
	    server->settings.connections[channel].phase == FREE) {
		return NULL;
	}
	return &server->settings.connections[channel].peer;
}

enum omb_result omb_server_run(struct omb_server *server, uint32_t wait_ms)
{
	const struct omb_transport *transport = server->transport;
	uint64_t deadline_us;
	uint64_t until_us;

	if (transport == NULL) {
		return OMB_ERROR_NOT_OPEN;
	}
	deadline_us = omb_server_deadline(server);
	until_us = after(now_us(server), wait_ms, 0U);
	transport->ops->wait(transport->context, deadline_us < until_us ? deadline_us : until_us);
	return omb_server_step(server);
}
