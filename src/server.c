/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server, on TCP or as the slave of a serial line; the header states the contract.
 *
 * Each connection receives one request, answers it and sends the whole reply before it receives
 * again. So a connection needs one buffer for each direction, and the requests behind the first
 * wait in the system. The index of a connection is its channel. A serial line is one connection, and
 * server_line.c serves it.
 */
#include "server_line.h"

#include <string.h>

#define WHOLE_MESSAGE_MS 5000U
#define REPLACE_IDLE_MS  60000U

/* How long to leave new clients waiting when the system has no descriptor or memory for them. */
#define PAUSE_MIN_MS 100U
#define PAUSE_MAX_MS 1000U

static bool is_serial(const struct omb_transport *transport)
{
	return transport->framing == OMB_FRAMING_RTU;
}

void omb_server_trace(const struct omb_server *server, size_t channel, bool sent,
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
static void begin_idle(const struct omb_server *server, struct omb_server_connection *connection)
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
static void end_connection(const struct omb_server *server, size_t channel, enum omb_result reason)
{
	const struct omb_transport *transport = server->transport;
	struct omb_server_connection *connection = &server->settings.connections[channel];

	if (connection->in_message) {
		omb_server_trace(server, channel, false, reason, connection->input.decoder.buffer,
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

size_t omb_server_carry_out(const struct omb_server_settings *settings,
			    const struct omb_access *access, const uint8_t *request,
			    size_t request_length, uint8_t *reply)
{
	size_t length;

	if (settings->begin != NULL) {
		settings->begin(settings->context);
	}
	length = omb_pdu_answer(settings->callbacks, access, request, request_length, reply,
				OMB_PDU_MAX);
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
	omb_server_trace(server, channel, false, OMB_OK, connection->input.decoder.buffer,
			 connection->input.decoder.length);
	length = omb_server_carry_out(settings, &access, request->pdu, request->pdu_length,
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
	uint64_t whole =
		after(connection->message_start_us, settings->whole_message_ms, WHOLE_MESSAGE_MS);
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
		omb_server_trace(server, channel, true, OMB_OK, connection->reply,
				 connection->reply_length);
		begin_idle(server, connection);
	} else if (now_us(server) >= connection->deadline_us) {
		end_connection(server, channel, OMB_ERROR_TIMEOUT);
	}
}

static void step_connection(const struct omb_server *server, size_t channel)
{
	const struct omb_server_connection *connection = &server->settings.connections[channel];

	if (connection->phase == RECEIVING) {
		step_receiving(server, channel);
	}
	if (connection->phase == REPLYING) {
		step_replying(server, channel);
	}
	/* close() has already ended the wait for a connection that is free. */
	if (connection->phase != FREE) {
		want(server, channel,
		     connection->phase == RECEIVING ? OMB_WANT_RECEIVE : OMB_WANT_SEND);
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
static void place_client(const struct omb_server *server, const struct omb_peer_address *peer)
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
		omb_server_line_begin(server);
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

enum omb_result omb_server_open(struct omb_server *server, struct omb_transport *transport,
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
	if (is_serial(transport) ? !omb_server_line_accepts(settings)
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
			(void)omb_server_line_end(server, OMB_ERROR_CLOSED);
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
		return omb_server_line_step(server);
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
		const struct omb_server_connection *connection = &server->settings.connections[i];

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
