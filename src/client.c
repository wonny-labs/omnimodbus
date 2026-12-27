/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The client: one open request on one connection, or as the master of a serial line. The header
 * states the contract.
 *
 * A request passes the phases below in their order. A step goes on from phase to phase until
 * nothing more can happen without waiting.
 */
#include "times.h"
#include <omnimodbus/client.h>

#include <string.h>

#define CHANNEL 0U

#define CONNECT_MS         5000U
#define REPLY_MS           1000U
#define WHOLE_REPLY_MS     5000U
#define BROADCAST_MS       100U
/* How often to ask a serial line whether a request has left, when it should have by its length. */
#define SENT_AGAIN_US      1000U
/* How often one step receives bytes that came too early; together more than the longest frame. */
#define EARLY_ROUNDS       64U
/* How many frames one step skips while it looks for the reply to the open request. */
#define SKIPPED_FRAMES_MAX 16U

#define FUNCTION_MAX           0x7FU
#define EXCEPTION_REPLY_LENGTH 2U

enum connection {
	CLOSED,
	OPENING,
	OPEN,
};

enum phase {
	IDLE, /* no open request */
	CONNECTING,
	CLEARING, /* takes what came before the request, such as late replies; line: also silence */
	SENDING,
	DRAINING, /* the transport has the whole request, and a serial line still sends it */
	RECEIVING,
};

/* The deadline of a phase that has not begun: step at once. */
#define AT_ONCE 0U

static bool is_serial(const struct omb_client *client)
{
	return client->transport->framing == OMB_FRAMING_RTU;
}

/* The PDU of the request. On both kinds of transport, the unit is the byte before it. */
static uint8_t *request_pdu(struct omb_client *client)
{
	return &client->frame[is_serial(client) ? OMB_RTU_HEADER_LENGTH
						: OMB_TCP_HEADER_LENGTH];
}

static bool is_broadcast(const struct omb_client *client)
{
	return is_serial(client) && client->frame[0] == OMB_RTU_BROADCAST;
}

static void trace(const struct omb_client *client, bool sent, enum omb_result result,
		  const uint8_t *data, size_t length)
{
	const struct omb_transport *transport = client->transport;
	struct omb_trace_event event;

	if (client->settings.trace == NULL) {
		return;
	}
	event = (struct omb_trace_event){
		.time_us = transport->ops->now_us(transport->context),
		.channel = CHANNEL,
		.sent = sent,
		.result = result,
		.data = data,
		.length = length,
	};
	client->settings.trace(client->settings.trace_context, &event);
}

static void trace_received(const struct omb_client *client, enum omb_result result,
			   const struct omb_tcp_frame *frame)
{
	/* The decoder keeps the whole frame together. */
	trace(client, false, result, frame->pdu - OMB_TCP_HEADER_LENGTH,
	      OMB_TCP_HEADER_LENGTH + frame->pdu_length);
}

/* What came of a message so far. */
static void trace_message(const struct omb_client *client, enum omb_result result)
{
	if (is_serial(client)) {
		trace(client, false, result, client->input.line, client->line_length);
	} else {
		trace(client, false, result, client->input.decoder.buffer,
		      client->input.decoder.length);
	}
}

static enum omb_result try_open(struct omb_client *client)
{
	const struct omb_transport *transport = client->transport;
	enum omb_result result = transport->ops->open(transport->context);

	if (result == OMB_OK) {
		client->connection = OPEN;
		/* Nobody has listened to a serial line before, so its silence begins now. */
		client->last_byte_us = transport->ops->now_us(transport->context);
	} else if (result == OMB_PENDING) {
		client->connection = OPENING;
	} else {
		client->connection = CLOSED;
	}
	return result;
}

/* Forgets what came of a message. */
static void end_message(struct omb_client *client)
{
	client->input = (union omb_client_input){.decoder = {.length = 0U}};
	client->line_length = 0U;
	client->in_message = false;
}

static void close_connection(struct omb_client *client)
{
	const struct omb_transport *transport = client->transport;

	if (client->connection != CLOSED) {
		transport->ops->close(transport->context, CHANNEL);
		client->connection = CLOSED;
	}
	end_message(client);
}

enum omb_result omb_client_open(struct omb_client *client,
				struct omb_transport *transport,
				const struct omb_client_settings *settings)
{
	enum omb_result result;

	if (client == NULL || transport == NULL || transport->ops == NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	/* An open client would lose its connection or its port. */
	if (client->transport != NULL) {
		return OMB_ERROR_ALREADY_OPEN;
	}
	/* A server's transport listens; it does not connect. */
	if (transport->ops->accept != NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	/* It can be without a connection at the moment, so that its open() would not refuse. */
	if (transport->in_use) {
		return OMB_ERROR_ALREADY_OPEN;
	}
	*client = (struct omb_client){.transport = transport};
	if (settings != NULL) {
		client->settings = *settings;
	}
	result = try_open(client);
	/* With reconnect, the first request tries again, so nothing has failed for good yet. But
	 * a transport that the program itself has opened is a mistake. */
	if (result == OMB_OK || result == OMB_PENDING ||
	    (client->settings.reconnect && result != OMB_ERROR_ALREADY_OPEN)) {
		transport->in_use = true;
		return OMB_OK;
	}
	*client = (struct omb_client){0};
	return result;
}

void omb_client_close(struct omb_client *client)
{
	struct omb_transport *transport = client->transport;

	if (transport != NULL) {
		close_connection(client);
		/* A connection that had ended before keeps what the open request waited for. */
		transport->ops->want(transport->context, CHANNEL, 0U);
		transport->in_use = false;
	}
	*client = (struct omb_client){0};
}

/* Builds the request PDU and returns its length, or 0 when the request is not valid. */
static size_t build_pdu(uint8_t *pdu, const struct omb_request *request)
{
	const size_t size = OMB_PDU_MAX;
	const uint8_t function = request->function;
	const uint16_t address = request->address;
	bool has_reply = request->reply != NULL && request->reply_size >= OMB_PDU_MAX &&
			 request->reply_length != NULL;

	if (request->raw != NULL) {
		if (!has_reply || request->raw_length == 0U ||
		    request->raw_length > OMB_PDU_MAX || request->raw[0] == 0U ||
		    request->raw[0] > FUNCTION_MAX) {
			return 0U;
		}
		memcpy(pdu, request->raw, request->raw_length);
		return request->raw_length;
	}
	switch (function) {
	case OMB_READ_COILS:
	case OMB_READ_DISCRETE_INPUTS:
		return request->bits == NULL ? 0U
					     : omb_pdu_build_read(pdu, size, function, address,
								  request->quantity);
	case OMB_READ_HOLDING_REGISTERS:
	case OMB_READ_INPUT_REGISTERS:
		return request->registers == NULL
			       ? 0U
			       : omb_pdu_build_read(pdu, size, function, address,
						    request->quantity);
	case OMB_WRITE_SINGLE_COIL:
	case OMB_WRITE_MULTIPLE_COILS:
		if (request->write_bits == NULL) {
			return 0U;
		}
		return omb_pdu_build_write_coils(
			pdu, size, function, address,
			function == OMB_WRITE_SINGLE_COIL ? 1U : request->quantity,
			request->write_bits);
	case OMB_WRITE_SINGLE_REGISTER:
	case OMB_WRITE_MULTIPLE_REGISTERS:
		if (request->write_registers == NULL) {
			return 0U;
		}
		return omb_pdu_build_write_registers(
			pdu, size, function, address,
			function == OMB_WRITE_SINGLE_REGISTER ? 1U : request->quantity,
			request->write_registers);
	case OMB_REPORT_SERVER_ID:
		return has_reply ? omb_pdu_build_report_server_id(pdu, size) : 0U;
	case OMB_MASK_WRITE_REGISTER:
		return omb_pdu_build_mask_write_register(pdu, size, address, request->and_mask,
							 request->or_mask);
	case OMB_WRITE_READ_REGISTERS:
		if (request->write_registers == NULL || request->registers == NULL) {
			return 0U;
		}
		return omb_pdu_build_write_read_registers(pdu, size, request->write_address,
							  request->write_quantity,
							  request->write_registers, address,
							  request->quantity);
	default:
		return 0U;
	}
}

/* Completes the frame of the request around its unit and PDU; false when the unit is not valid. */
static bool finish_frame(struct omb_client *client)
{
	const uint8_t unit = request_pdu(client)[-1];
	const uint8_t unit_max = client->settings.unit_max != 0U ? client->settings.unit_max
								 : OMB_RTU_UNIT_MAX;

	client->frame_length =
		is_serial(client)
			? omb_rtu_frame_finish(client->frame, sizeof(client->frame), unit,
					       unit_max, client->pdu_length)
			: omb_tcp_frame_finish(client->frame, sizeof(client->frame),
					       client->transaction, unit,
					       client->pdu_length);
	return client->frame_length > 0U;
}

/* Sends the frame from its start. */
static void begin_exchange(struct omb_client *client)
{
	client->sent = 0U;
	client->other_unit = false;
	client->phase = client->connection == OPEN ? CLEARING : CONNECTING;
	client->deadline_us = AT_ONCE;
}

enum omb_result omb_client_start(struct omb_client *client,
				 const struct omb_request *request)
{
	if (client == NULL || request == NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	if (client->transport == NULL) {
		return OMB_ERROR_NOT_OPEN;
	}
	if (client->phase != IDLE) {
		return OMB_ERROR_BUSY;
	}
	client->pdu_length = build_pdu(request_pdu(client), request);
	request_pdu(client)[-1] = request->unit;
	client->transaction++;
	if (client->pdu_length == 0U || !finish_frame(client)) {
		return OMB_ERROR_ARGUMENT;
	}
	client->reconnected = false;
	client->retries_left = client->settings.retries;
	client->raw = request->raw != NULL;
	client->registers = request->registers;
	client->bits = request->bits;
	client->reply = request->reply;
	client->reply_length = request->reply_length;
	begin_exchange(client);
	return OMB_OK;
}

static enum omb_result finish(struct omb_client *client,
			      enum omb_result result)
{
	client->phase = IDLE;
	return result;
}

/* Receives up to the end of one frame. frame->pdu is NULL when the frame needs more bytes. */
static enum omb_result receive_frame(struct omb_client *client, uint64_t now_us,
				     struct omb_tcp_frame *frame)
{
	const struct omb_transport *transport = client->transport;
	uint8_t bytes[OMB_TCP_FRAME_MAX];
	enum omb_result result;

	*frame = (struct omb_tcp_frame){0};
	do {
		struct omb_received received = {0};
		const uint8_t *data = bytes;
		size_t length;

		/* Never asks for a byte of the next frame, so that it stays in the system. */
		result = transport->ops->receive(transport->context, CHANNEL, bytes,
						 omb_tcp_decoder_missing(&client->input.decoder),
						 &received);
		if (result != OMB_OK || received.count == 0U) {
			return result;
		}
		if (!client->in_message) {
			client->in_message = true;
			client->message_start_us = now_us;
		}
		client->last_byte_us = now_us;
		length = received.count;
		result = omb_tcp_decode(&client->input.decoder, &data, &length, frame);
	} while (result == OMB_OK && frame->pdu == NULL);
	if (result == OMB_OK) {
		client->in_message = false;
	}
	return result;
}

static bool is_exception(enum omb_result result)
{
	return (unsigned int)result >= 1U && (unsigned int)result <= UINT8_MAX;
}

/* Checks a raw reply as far as the function code. */
static enum omb_result check_raw_reply(uint8_t function, const uint8_t *pdu,
				       size_t pdu_length)
{
	if (pdu[0] == function) {
		return OMB_OK;
	}
	if (pdu[0] != (function | OMB_EXCEPTION_FLAG)) {
		return OMB_ERROR_FUNCTION_MISMATCH;
	}
	if (pdu_length != EXCEPTION_REPLY_LENGTH || pdu[1] == 0U) {
		return OMB_ERROR_MALFORMED;
	}
	return (enum omb_result)pdu[1];
}

/* Checks the reply and hands out its data. */
static enum omb_result take_reply(struct omb_client *client, const uint8_t *pdu,
				  size_t pdu_length)
{
	const uint8_t *request = request_pdu(client);
	const uint8_t *data;
	enum omb_result result;

	if (client->raw) {
		result = check_raw_reply(request[0], pdu, pdu_length);
		if (result == OMB_OK) {
			memcpy(client->reply, pdu, pdu_length);
			*client->reply_length = pdu_length;
		}
		return result;
	}
	result = omb_pdu_reply_check(request, client->pdu_length, pdu, pdu_length, &data);
	if (result != OMB_OK) {
		return result;
	}
	switch (request[0]) {
	case OMB_READ_COILS:
	case OMB_READ_DISCRETE_INPUTS:
		omb_copy_bits(client->bits, data, (size_t)request[3] << 8 | request[4]);
		break;
	case OMB_READ_HOLDING_REGISTERS:
	case OMB_READ_INPUT_REGISTERS:
	case OMB_WRITE_READ_REGISTERS:
		omb_get_registers(client->registers, data, pdu[1] / 2U);
		break;
	case OMB_REPORT_SERVER_ID:
		memcpy(client->reply, data, pdu[1]);
		*client->reply_length = pdu[1];
		break;
	default:
		break;
	}
	return OMB_OK;
}

static bool may_connect(const struct omb_client *client)
{
	return client->settings.reconnect && !client->reconnected;
}

/* The request failed. Starts it again if the settings allow it, else ends it. */
static enum omb_result fail(struct omb_client *client, enum omb_result result)
{
	if (client->connection == CLOSED && !may_connect(client)) {
		return finish(client, result);
	}
	if (client->sent > 0U) {
		/* The server may have carried it out, so the caller decides about a repetition. */
		if (client->retries_left == 0U) {
			return finish(client, result);
		}
		client->retries_left--;
		/* A late reply to the first try must not pass for one to the repetition. */
		client->transaction++;
		(void)finish_frame(client);
	} else if (result == OMB_ERROR_TIMEOUT) {
		/* A new connection would need the same time once more. */
		return finish(client, result);
	}
	begin_exchange(client);
	return OMB_PENDING;
}

/* Fails the request and closes the connection, which is of no use any more. */
static enum omb_result fail_and_close(struct omb_client *client,
				      enum omb_result result)
{
	if (client->in_message) {
		trace_message(client, result);
	}
	close_connection(client);
	return fail(client, result);
}

/* Each of these goes on with one phase. OMB_PENDING: the phase waits, or the next one has
 * begun. What has happened counts before the time: a program may step late. */

static enum omb_result step_connecting(struct omb_client *client, uint64_t now_us)
{
	enum omb_result result;

	if (client->connection == CLOSED && may_connect(client)) {
		client->reconnected = true;
	} else if (client->connection == CLOSED) {
		return finish(client, OMB_ERROR_CLOSED);
	}
	if (client->deadline_us == AT_ONCE) {
		client->deadline_us = after(now_us, client->settings.connect_ms, CONNECT_MS);
	}
	result = try_open(client);
	if (result == OMB_PENDING) {
		return now_us < client->deadline_us
			       ? OMB_PENDING
			       : fail_and_close(client, OMB_ERROR_TIMEOUT);
	}
	if (result != OMB_OK) {
		return fail(client, result);
	}
	client->phase = CLEARING;
	client->deadline_us = AT_ONCE;
	return OMB_PENDING;
}

/* How long the request takes on a serial line. */
static uint64_t time_on_line(const struct omb_client *client)
{
	return (uint64_t)client->frame_length * client->transport->character_us;
}

/* Drops bytes that belong to no request. More of the same may still be on its way. */
static void drop_from_line(struct omb_client *client,
			   const struct omb_received *received,
			   enum omb_result reason)
{
	if (received->count > 0U || received->damaged) {
		trace(client, false, reason, client->input.line, received->count);
		client->last_byte_us = received->last_byte_us;
		client->unsettled = true;
	}
}

/* The same as step_clearing() for a serial line, which must also be silent before a request (MSL
 * 2.5.1.1). */
static enum omb_result step_clearing_line(struct omb_client *client, uint64_t now_us)
{
	const struct omb_transport *transport = client->transport;
	struct omb_received received = {0};
	enum omb_result result =
		transport->ops->receive(transport->context, CHANNEL, client->input.line,
					sizeof(client->input.line), &received);
	uint64_t free_us;

	if (client->deadline_us == AT_ONCE) {
		const uint64_t start_us = later(now_us, client->quiet_until_us);

		/* Also enough for the silence itself when the time for a reply is very short. */
		client->limit_us = later(after(start_us, client->settings.reply_ms, REPLY_MS),
					 start_us + 2U * (uint64_t)transport->piece_gap_us);
	}
	if (result != OMB_OK) {
		return fail_and_close(client, result);
	}
	drop_from_line(client, &received, OMB_ERROR_TIMEOUT);
	if (now_us >= client->limit_us) {
		return fail(client, OMB_ERROR_TIMEOUT);
	}
	free_us = client->last_byte_us +
		  (client->unsettled ? transport->piece_gap_us : transport->silence_us);
	free_us = later(free_us, client->quiet_until_us);
	if (now_us >= free_us && received.count == 0U && !received.damaged) {
		client->unsettled = false;
		client->phase = SENDING;
		/* A driver with small buffers takes the last bytes only when the others have left. */
		client->deadline_us = after(now_us, client->settings.reply_ms, REPLY_MS) +
				      time_on_line(client);
		return OMB_PENDING;
	}
	client->deadline_us = free_us < client->limit_us ? free_us : client->limit_us;
	return OMB_PENDING;
}

static enum omb_result step_clearing(struct omb_client *client, uint64_t now_us)
{
	struct omb_tcp_frame frame;
	enum omb_result result = receive_frame(client, now_us, &frame);

	if (client->deadline_us == AT_ONCE) {
		client->deadline_us = after(now_us, client->settings.reply_ms, REPLY_MS);
	}
	if (result != OMB_OK) {
		return fail_and_close(client, result);
	}
	if (frame.pdu == NULL) {
		/* A first part of a late reply may stay in the decoder; the rest completes it. */
		client->phase = SENDING;
		return OMB_PENDING;
	}
	trace_received(client, OMB_ERROR_TIMEOUT, &frame);
	/* One message for each step. */
	return now_us < client->deadline_us ? OMB_PENDING
					    : fail_and_close(client, OMB_ERROR_TIMEOUT);
}

static enum omb_result step_sending(struct omb_client *client, uint64_t now_us)
{
	const struct omb_transport *transport = client->transport;
	size_t count = 0U;
	enum omb_result result =
		transport->ops->send(transport->context, CHANNEL, &client->frame[client->sent],
				     client->frame_length - client->sent, &count);

	if (result != OMB_OK) {
		return fail_and_close(client, result);
	}
	client->sent += count;
	if (client->sent == client->frame_length) {
		trace(client, true, OMB_OK, client->frame, client->frame_length);
		client->phase = DRAINING;
		client->echo_open = client->transport->local_echo;
		client->echo_wrong = false;
		client->deadline_us = now_us + time_on_line(client);
		client->limit_us =
			after(client->deadline_us, client->settings.reply_ms, REPLY_MS);
		return OMB_PENDING;
	}
	/* The server has a part of the request, and the next one would continue it. */
	return now_us < client->deadline_us ? OMB_PENDING
					    : fail_and_close(client, OMB_ERROR_TIMEOUT);
}

/* How many bytes the echo or the reply still needs, or could have. */
static size_t missing_on_line(const struct omb_client *client)
{
	size_t missing;

	if (client->echo_open) {
		return client->frame_length - client->line_length;
	}
	missing = omb_rtu_reply_missing(client->input.line, client->line_length);
	return missing == OMB_RTU_LENGTH_UNKNOWN ? sizeof(client->input.line) - client->line_length
						 : missing;
}

/* Receives up to the end of the echo or of the reply, but no byte of what follows. *missing is 0
 * at this end. OMB_ERROR_LINE: a damaged character or a wrong echo. */
static enum omb_result receive_on_line(struct omb_client *client, size_t *missing)
{
	const struct omb_transport *transport = client->transport;

	while ((*missing = missing_on_line(client)) > 0U) {
		struct omb_received received = {0};
		enum omb_result result = transport->ops->receive(
			transport->context, CHANNEL, &client->input.line[client->line_length],
			*missing, &received);

		if (result != OMB_OK || (received.count == 0U && !received.damaged)) {
			return result;
		}
		client->line_length += received.count;
		client->in_message = true;
		client->last_byte_us = received.last_byte_us;
		if (received.damaged ||
		    (client->echo_open &&
		     memcmp(client->input.line, client->frame, client->line_length) != 0)) {
			return OMB_ERROR_LINE;
		}
	}
	return OMB_OK;
}

/* Whether the request has left. On a serial line without an echo, what came before that is no reply,
 * so it is dropped. The order matters: bytes that were read before sent() was false came too early,
 * but when it is true, they can be the start of the reply, and stay. After many bytes, the next step
 * goes on, and it comes at once, because received bytes end the wait. */
static enum omb_result has_left(struct omb_client *client, bool *left)
{
	const struct omb_transport *transport = client->transport;
	struct omb_received received = {0};
	unsigned int rounds = 0U;

	do {
		if (is_serial(client) && !transport->local_echo) {
			enum omb_result result = transport->ops->receive(
				transport->context, CHANNEL, client->input.line,
				omb_rtu_reply_missing(client->input.line, 0U), &received);

			if (result != OMB_OK) {
				return result;
			}
		}
		*left = transport->ops->sent(transport->context, CHANNEL);
		if (!*left || received.damaged || is_broadcast(client)) {
			drop_from_line(client, &received, OMB_ERROR_TIMEOUT);
		} else if (received.count > 0U) {
			client->line_length = received.count;
			client->in_message = true;
		}
		rounds++;
	} while (!*left && (received.count > 0U || received.damaged) && rounds < EARLY_ROUNDS);
	return OMB_OK;
}

/* The echo is taken while the request still leaves, because the port may hold less than a frame. What
 * comes behind the echo stays in the system. After an error, the request must leave first. */
static enum omb_result take_echo(struct omb_client *client)
{
	size_t missing;
	enum omb_result result;

	if (!client->echo_open || client->echo_wrong) {
		return OMB_OK;
	}
	result = receive_on_line(client, &missing);
	client->echo_wrong = result == OMB_ERROR_LINE;
	return client->echo_wrong ? OMB_OK : result;
}

static enum omb_result step_draining(struct omb_client *client, uint64_t now_us)
{
	bool left;
	enum omb_result result = take_echo(client);

	if (result == OMB_OK) {
		result = has_left(client, &left);
	}
	if (result != OMB_OK) {
		return fail_and_close(client, result);
	}
	if (!left) {
		if (now_us >= client->limit_us) {
			/* The request could still leave at any time; closing discards it. */
			return fail_and_close(client, OMB_ERROR_TIMEOUT);
		}
		if (now_us >= client->deadline_us) {
			client->deadline_us = now_us + SENT_AGAIN_US;
		}
		return OMB_PENDING;
	}
	client->phase = RECEIVING;
	if (is_serial(client)) {
		client->last_byte_us = now_us;
	}
	client->reply_deadline_us =
		is_broadcast(client) ? after(now_us, client->settings.broadcast_ms, BROADCAST_MS)
				     : after(now_us, client->settings.reply_ms, REPLY_MS);
	return OMB_PENDING;
}

/* When the message that has begun must end or go on. */
static uint64_t message_deadline(const struct omb_client *client)
{
	uint64_t whole = after(client->message_start_us, client->settings.whole_reply_ms,
			       WHOLE_REPLY_MS);
	uint64_t gap = after(client->last_byte_us, client->settings.byte_gap_ms, 0U);

	return client->settings.byte_gap_ms != 0U && gap < whole ? gap : whole;
}

/* A program may step late, and then the right reply may wait behind late replies to earlier
 * requests. So a step reads past these first and looks at the time after that. */
static enum omb_result step_receiving(struct omb_client *client, uint64_t now_us)
{
	const bool reply_time_is_over = now_us >= client->reply_deadline_us;
	unsigned int skipped_frames = 0U;
	struct omb_tcp_frame frame;

	do {
		enum omb_result result = receive_frame(client, now_us, &frame);

		if (result != OMB_OK) {
			return fail_and_close(client, result);
		}
		if (omb_tcp_reply_matches(&frame, client->transaction)) {
			bool valid;

			result = take_reply(client, frame.pdu, frame.pdu_length);
			valid = result == OMB_OK || is_exception(result);
			trace_received(client, valid ? OMB_OK : result, &frame);
			return valid ? finish(client, result) : fail(client, result);
		}
		if (frame.pdu != NULL) {
			trace_received(client, OMB_ERROR_TIMEOUT, &frame);
			skipped_frames++;
		}
	} while (frame.pdu != NULL && skipped_frames < SKIPPED_FRAMES_MAX);
	/* When the time is over, a part behind a late reply gets no time of its own: late replies
	 * could go on like this for ever. */
	client->deadline_us = client->in_message && !(reply_time_is_over && skipped_frames > 0U)
				      ? message_deadline(client)
				      : client->reply_deadline_us;
	if (now_us < client->deadline_us) {
		return OMB_PENDING;
	}
	/* After a part of a reply, nobody knows when the rest comes. Without one, the transaction
	 * identifier tells a late reply apart, so the connection is still good (MTG 4.4.1.3). */
	return client->in_message ? fail_and_close(client, OMB_ERROR_TIMEOUT)
				  : fail(client, OMB_ERROR_TIMEOUT);
}

/* The request fails because of what came on the serial line. RTU has no transaction identifier, so
 * nothing may be sent while the right reply can still come (MSL 2.4.1). */
static enum omb_result fail_on_line(struct omb_client *client,
				    enum omb_result result)
{
	trace_message(client, result);
	end_message(client);
	client->quiet_until_us = client->reply_deadline_us;
	client->unsettled = true;
	return fail(client, result);
}

/* A frame has ended. OMB_ERROR_UNIT_MISMATCH: it is from another unit and is dropped, and the
 * wait goes on (MSL 2.4.1). */
static enum omb_result take_from_line(struct omb_client *client)
{
	const uint8_t *pdu;
	size_t pdu_length;
	enum omb_result result =
		omb_rtu_reply_check(client->input.line, client->line_length, client->frame[0],
				    &pdu, &pdu_length);

	if (result == OMB_ERROR_UNIT_MISMATCH) {
		trace_message(client, result);
		end_message(client);
		client->other_unit = true;
		client->unsettled = true;
		return result;
	}
	if (result == OMB_OK) {
		result = take_reply(client, pdu, pdu_length);
	}
	if (result != OMB_OK && !is_exception(result)) {
		return fail_on_line(client, result);
	}
	trace_message(client, OMB_OK);
	end_message(client);
	client->unsettled = false;
	return finish(client, result);
}

/* The wait after a broadcast. No slave replies, so every byte is dropped. */
static enum omb_result step_after_broadcast(struct omb_client *client,
					    uint64_t now_us)
{
	const struct omb_transport *transport = client->transport;
	struct omb_received received = {0};
	enum omb_result result =
		transport->ops->receive(transport->context, CHANNEL, client->input.line,
					sizeof(client->input.line), &received);

	if (result != OMB_OK) {
		return fail_and_close(client, result);
	}
	drop_from_line(client, &received, OMB_ERROR_UNIT_MISMATCH);
	client->deadline_us = client->reply_deadline_us;
	if (now_us < client->deadline_us) {
		return OMB_PENDING;
	}
	if (client->raw) {
		*client->reply_length = 0U;
	}
	return finish(client, OMB_OK);
}

/* Reads past the frames of other units first, as step_receiving() does with late replies. */
static enum omb_result step_receiving_line(struct omb_client *client, uint64_t now_us)
{
	const bool reply_time_is_over = now_us >= client->reply_deadline_us;
	unsigned int skipped_frames = 0U;

	if (!client->echo_open && is_broadcast(client)) {
		return step_after_broadcast(client, now_us);
	}
	while (skipped_frames < SKIPPED_FRAMES_MAX) {
		size_t missing = 0U;
		enum omb_result result = client->echo_open && client->echo_wrong
						 ? OMB_ERROR_LINE
						 : receive_on_line(client, &missing);

		if (result == OMB_ERROR_LINE) {
			return fail_on_line(client, result);
		}
		if (result != OMB_OK) {
			return fail_and_close(client, result);
		}
		if (missing > 0U && (!client->in_message ||
				     now_us < client->last_byte_us + client->transport->piece_gap_us)) {
			break;
		}
		if (client->echo_open) {
			if (missing > 0U) {
				return fail_on_line(client, OMB_ERROR_LINE);
			}
			client->echo_open = false;
			end_message(client);
			client->deadline_us = AT_ONCE;
			return OMB_PENDING;
		}
		/* Only a reply of unknown length ends at a pause. */
		if (missing > 0U &&
		    omb_rtu_reply_missing(client->input.line, client->line_length) !=
			    OMB_RTU_LENGTH_UNKNOWN) {
			return fail_on_line(client, OMB_ERROR_MALFORMED);
		}
		result = take_from_line(client);
		if (result != OMB_ERROR_UNIT_MISMATCH) {
			return result;
		}
		skipped_frames++;
	}
	if (client->in_message) {
		if (reply_time_is_over && skipped_frames > 0U) {
			return fail_on_line(client, OMB_ERROR_UNIT_MISMATCH);
		}
		client->deadline_us = client->last_byte_us + client->transport->piece_gap_us;
		return OMB_PENDING;
	}
	client->deadline_us = client->reply_deadline_us;
	if (!reply_time_is_over) {
		return OMB_PENDING;
	}
	if (is_broadcast(client)) {
		/* Without its echo. Nobody would reply either, so this is no error. */
		client->echo_open = false;
		return step_after_broadcast(client, now_us);
	}
	return fail(client, client->other_unit ? OMB_ERROR_UNIT_MISMATCH
					       : OMB_ERROR_TIMEOUT);
}

/* What a phase waits for. A serial port can almost always take bytes, so only SENDING wants that. */
static unsigned int events_of(const struct omb_client *client)
{
	switch (client->phase) {
	case CONNECTING:
	case SENDING:
		return OMB_WANT_SEND;
	case CLEARING:
		return is_serial(client) ? OMB_WANT_RECEIVE
					 : OMB_WANT_RECEIVE | OMB_WANT_SEND;
	case DRAINING:
		/* What comes behind the echo stays in the system until the request has left. */
		return client->echo_open &&
				       (client->echo_wrong || missing_on_line(client) == 0U)
			       ? 0U
			       : OMB_WANT_RECEIVE;
	case RECEIVING:
		return OMB_WANT_RECEIVE;
	default:
		return 0U;
	}
}

enum omb_result omb_client_step(struct omb_client *client)
{
	const struct omb_transport *transport = client->transport;
	enum omb_result result;
	uint64_t now_us;
	bool serial;
	int phase;

	if (transport == NULL) {
		return OMB_ERROR_NOT_OPEN;
	}
	if (client->phase == IDLE) {
		return OMB_ERROR_ARGUMENT;
	}
	now_us = transport->ops->now_us(transport->context);
	serial = is_serial(client);
	do {
		phase = client->phase;
		if (phase == CONNECTING) {
			result = step_connecting(client, now_us);
		} else if (phase == CLEARING) {
			result = serial ? step_clearing_line(client, now_us)
					: step_clearing(client, now_us);
		} else if (phase == SENDING) {
			result = step_sending(client, now_us);
		} else if (phase == DRAINING) {
			result = step_draining(client, now_us);
		} else {
			result = serial ? step_receiving_line(client, now_us)
					: step_receiving(client, now_us);
		}
	} while (result == OMB_PENDING && client->phase > phase);
	transport->ops->want(transport->context, CHANNEL,
			     result == OMB_PENDING ? events_of(client) : 0U);
	return result;
}

uint64_t omb_client_deadline(const struct omb_client *client)
{
	uint64_t step_us;

	if (client->phase == IDLE) {
		return OMB_NEVER;
	}
	step_us = client->transport->step_us;
	return step_us != 0U && step_us < client->deadline_us ? step_us : client->deadline_us;
}

bool omb_client_is_connected(const struct omb_client *client)
{
	return client->connection == OPEN;
}

/* The blocking form. */
static enum omb_result run(struct omb_client *client,
			   const struct omb_request *request)
{
	enum omb_result result = omb_client_start(client, request);

	if (result != OMB_OK) {
		return result;
	}
	while ((result = omb_client_step(client)) == OMB_PENDING) {
		const struct omb_transport *transport = client->transport;

		transport->ops->wait(transport->context, omb_client_deadline(client));
	}
	return result;
}

enum omb_result omb_read_coils(struct omb_client *client, uint8_t unit,
			       uint16_t address, uint16_t quantity, uint8_t *bits)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_COILS,
					    .address = address,
					    .quantity = quantity,
					    .bits = bits};

	return run(client, &request);
}

enum omb_result omb_read_discrete_inputs(struct omb_client *client,
					 uint8_t unit, uint16_t address,
					 uint16_t quantity, uint8_t *bits)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_DISCRETE_INPUTS,
					    .address = address,
					    .quantity = quantity,
					    .bits = bits};

	return run(client, &request);
}

enum omb_result omb_read_holding_registers(struct omb_client *client,
					   uint8_t unit, uint16_t address,
					   uint16_t quantity, uint16_t *registers)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_HOLDING_REGISTERS,
					    .address = address,
					    .quantity = quantity,
					    .registers = registers};

	return run(client, &request);
}

enum omb_result omb_read_input_registers(struct omb_client *client,
					 uint8_t unit, uint16_t address,
					 uint16_t quantity, uint16_t *registers)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_INPUT_REGISTERS,
					    .address = address,
					    .quantity = quantity,
					    .registers = registers};

	return run(client, &request);
}

enum omb_result omb_write_coil(struct omb_client *client, uint8_t unit,
			       uint16_t address, bool on)
{
	const uint8_t bit = on ? 1U : 0U;
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_SINGLE_COIL,
					    .address = address,
					    .write_bits = &bit};

	return run(client, &request);
}

enum omb_result omb_write_register(struct omb_client *client, uint8_t unit,
				   uint16_t address, uint16_t value)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_SINGLE_REGISTER,
					    .address = address,
					    .write_registers = &value};

	return run(client, &request);
}

enum omb_result omb_write_coils(struct omb_client *client, uint8_t unit,
				uint16_t address, uint16_t quantity,
				const uint8_t *bits)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_MULTIPLE_COILS,
					    .address = address,
					    .quantity = quantity,
					    .write_bits = bits};

	return run(client, &request);
}

enum omb_result omb_write_registers(struct omb_client *client, uint8_t unit,
				    uint16_t address, uint16_t quantity,
				    const uint16_t *registers)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_MULTIPLE_REGISTERS,
					    .address = address,
					    .quantity = quantity,
					    .write_registers = registers};

	return run(client, &request);
}

enum omb_result omb_report_server_id(struct omb_client *client, uint8_t unit,
				     uint8_t *data, size_t size, size_t *length)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_REPORT_SERVER_ID,
					    .reply = data,
					    .reply_size = size,
					    .reply_length = length};

	return run(client, &request);
}

enum omb_result omb_mask_write_register(struct omb_client *client,
					uint8_t unit, uint16_t address,
					uint16_t and_mask, uint16_t or_mask)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_MASK_WRITE_REGISTER,
					    .address = address,
					    .and_mask = and_mask,
					    .or_mask = or_mask};

	return run(client, &request);
}

enum omb_result omb_write_read_registers(struct omb_client *client,
					 uint8_t unit, uint16_t write_address,
					 uint16_t write_quantity,
					 const uint16_t *write_registers,
					 uint16_t read_address,
					 uint16_t read_quantity, uint16_t *registers)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_READ_REGISTERS,
					    .address = read_address,
					    .quantity = read_quantity,
					    .write_address = write_address,
					    .write_quantity = write_quantity,
					    .write_registers = write_registers,
					    .registers = registers};

	return run(client, &request);
}

enum omb_result omb_raw_request(struct omb_client *client, uint8_t unit,
				const uint8_t *request, size_t request_length,
				uint8_t *reply, size_t reply_size,
				size_t *reply_length)
{
	const struct omb_request raw = {.unit = unit,
					.raw = request,
					.raw_length = request_length,
					.reply = reply,
					.reply_size = reply_size,
					.reply_length = reply_length};

	return run(client, &raw);
}
