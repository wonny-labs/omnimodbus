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
#include <omnimodbus/client.h>

#include <omnimodbus/rtu_frame.h>
#include <string.h>

#define CHANNEL 0U

#define CONNECT_MS     5000U
#define REPLY_MS       1000U
#define WHOLE_REPLY_MS 5000U
#define BROADCAST_MS   100U
/* How often to ask a serial line whether a request has left, when it should have by its length. */
#define SENT_AGAIN_US  1000U
/* How often one step receives bytes that came too early; together more than the longest frame. */
#define EARLY_ROUNDS   64U

#define FUNCTION_MAX           0x7FU
#define EXCEPTION_REPLY_LENGTH 2U
#define EXCEPTION_CODE_MAX     0x0BU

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
	LEAVING, /* the transport has the whole request, and a serial line still sends it */
	RECEIVING,
};

/* The deadline of a phase that has not begun: step at once. */
#define AT_ONCE 0U

static uint64_t after(uint64_t start_us, uint32_t ms, uint32_t default_ms)
{
	return start_us + (uint64_t)(ms != 0U ? ms : default_ms) * 1000U;
}

static uint64_t later(uint64_t a_us, uint64_t b_us)
{
	return a_us > b_us ? a_us : b_us;
}

static bool is_serial(const struct omnimodbus_client *client)
{
	return client->transport->framing == OMNIMODBUS_FRAMING_RTU;
}

/* The PDU of the request. On both kinds of transport, the unit is the byte before it. */
static uint8_t *request_pdu(struct omnimodbus_client *client)
{
	return &client->frame[is_serial(client) ? OMNIMODBUS_RTU_HEADER_LENGTH
						: OMNIMODBUS_TCP_HEADER_LENGTH];
}

static bool is_broadcast(const struct omnimodbus_client *client)
{
	return is_serial(client) && client->frame[0] == OMNIMODBUS_RTU_BROADCAST;
}

static void trace(const struct omnimodbus_client *client, bool sent, enum omnimodbus_result result,
		  const uint8_t *data, size_t length)
{
	const struct omnimodbus_transport *transport = client->transport;
	struct omnimodbus_trace_event event;

	if (client->settings.trace == NULL) {
		return;
	}
	event = (struct omnimodbus_trace_event){
		.time_us = transport->ops->now_us(transport->context),
		.channel = CHANNEL,
		.sent = sent,
		.result = result,
		.data = data,
		.length = length,
	};
	client->settings.trace(client->settings.trace_context, &event);
}

static void trace_received(const struct omnimodbus_client *client, enum omnimodbus_result result,
			   const struct omnimodbus_tcp_frame *frame)
{
	/* The decoder keeps the whole frame together. */
	trace(client, false, result, frame->pdu - OMNIMODBUS_TCP_HEADER_LENGTH,
	      OMNIMODBUS_TCP_HEADER_LENGTH + frame->pdu_length);
}

static enum omnimodbus_result try_open(struct omnimodbus_client *client)
{
	const struct omnimodbus_transport *transport = client->transport;
	enum omnimodbus_result result = transport->ops->open(transport->context);

	if (result == OMNIMODBUS_OK) {
		client->connection = OPEN;
		/* Nobody has listened to a serial line before, so its silence begins now. */
		client->last_byte_us = transport->ops->now_us(transport->context);
	} else if (result == OMNIMODBUS_PENDING) {
		client->connection = OPENING;
	} else {
		client->connection = CLOSED;
	}
	return result;
}

/* Forgets the message in the decoder. */
static void end_message(struct omnimodbus_client *client)
{
	client->decoder = (struct omnimodbus_tcp_decoder){0};
	client->in_message = false;
}

static void close_connection(struct omnimodbus_client *client)
{
	const struct omnimodbus_transport *transport = client->transport;

	if (client->connection != CLOSED) {
		transport->ops->close(transport->context, CHANNEL);
		client->connection = CLOSED;
	}
	end_message(client);
}

enum omnimodbus_result omnimodbus_client_open(struct omnimodbus_client *client,
					      struct omnimodbus_transport *transport,
					      const struct omnimodbus_client_settings *settings)
{
	enum omnimodbus_result result;

	if (client == NULL || transport == NULL || transport->ops == NULL) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	/* An open client would lose its connection or its port. */
	if (client->transport != NULL) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	/* A server's transport listens; it does not connect. */
	if (transport->ops->accept != NULL) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	*client = (struct omnimodbus_client){.transport = transport};
	if (settings != NULL) {
		client->settings = *settings;
	}
	result = try_open(client);
	client->failure = result == OMNIMODBUS_PENDING ? OMNIMODBUS_OK : result;
	return OMNIMODBUS_OK;
}

void omnimodbus_client_close(struct omnimodbus_client *client)
{
	const struct omnimodbus_transport *transport = client->transport;

	if (transport != NULL) {
		close_connection(client);
		/* A connection that had ended before keeps what the open request waited for. */
		transport->ops->want(transport->context, CHANNEL, 0U);
	}
	*client = (struct omnimodbus_client){0};
}

/* Builds the request PDU and returns its length, or 0 when the request is not valid. */
static size_t build_pdu(uint8_t *pdu, const struct omnimodbus_request *request)
{
	const size_t size = OMNIMODBUS_PDU_MAX;
	const uint8_t function = request->function;
	const uint16_t address = request->address;
	bool has_reply = request->reply != NULL && request->reply_size >= OMNIMODBUS_PDU_MAX &&
			 request->reply_length != NULL;

	if (request->raw != NULL) {
		if (!has_reply || request->raw_length == 0U ||
		    request->raw_length > OMNIMODBUS_PDU_MAX || request->raw[0] == 0U ||
		    request->raw[0] > FUNCTION_MAX) {
			return 0U;
		}
		memcpy(pdu, request->raw, request->raw_length);
		return request->raw_length;
	}
	switch (function) {
	case OMNIMODBUS_READ_COILS:
	case OMNIMODBUS_READ_DISCRETE_INPUTS:
		return request->bits == NULL ? 0U
					     : omnimodbus_request_read(pdu, size, function, address,
								       request->quantity);
	case OMNIMODBUS_READ_HOLDING_REGISTERS:
	case OMNIMODBUS_READ_INPUT_REGISTERS:
		return request->registers == NULL
			       ? 0U
			       : omnimodbus_request_read(pdu, size, function, address,
							 request->quantity);
	case OMNIMODBUS_WRITE_SINGLE_COIL:
	case OMNIMODBUS_WRITE_MULTIPLE_COILS:
		if (request->write_bits == NULL) {
			return 0U;
		}
		return omnimodbus_request_write_coils(
			pdu, size, function, address,
			function == OMNIMODBUS_WRITE_SINGLE_COIL ? 1U : request->quantity,
			request->write_bits);
	case OMNIMODBUS_WRITE_SINGLE_REGISTER:
	case OMNIMODBUS_WRITE_MULTIPLE_REGISTERS:
		if (request->write_registers == NULL) {
			return 0U;
		}
		return omnimodbus_request_write_registers(
			pdu, size, function, address,
			function == OMNIMODBUS_WRITE_SINGLE_REGISTER ? 1U : request->quantity,
			request->write_registers);
	case OMNIMODBUS_REPORT_SERVER_ID:
		return has_reply ? omnimodbus_request_report_server_id(pdu, size) : 0U;
	case OMNIMODBUS_MASK_WRITE_REGISTER:
		return omnimodbus_request_mask_write_register(pdu, size, address, request->and_mask,
							      request->or_mask);
	case OMNIMODBUS_READ_WRITE_REGISTERS:
		if (request->write_registers == NULL || request->registers == NULL) {
			return 0U;
		}
		return omnimodbus_request_write_read_registers(pdu, size, request->write_address,
							       request->write_quantity,
							       request->write_registers, address,
							       request->quantity);
	default:
		return 0U;
	}
}

/* Completes the frame of the request around its unit and PDU; false when the unit is not valid. */
static bool finish_frame(struct omnimodbus_client *client)
{
	const uint8_t unit = request_pdu(client)[-1];
	const uint8_t unit_max = client->settings.unit_max != 0U ? client->settings.unit_max
								 : OMNIMODBUS_RTU_UNIT_MAX;

	client->frame_length =
		is_serial(client)
			? omnimodbus_rtu_frame_finish(client->frame, sizeof(client->frame), unit,
						      unit_max, client->pdu_length)
			: omnimodbus_tcp_frame_finish(client->frame, sizeof(client->frame),
						      client->transaction, unit,
						      client->pdu_length);
	return client->frame_length > 0U;
}

/* Sends the frame from its start. */
static void begin_exchange(struct omnimodbus_client *client)
{
	client->sent = 0U;
	client->overtime_end_us = 0U;
	client->other_unit = false;
	client->phase = client->connection == OPEN ? CLEARING : CONNECTING;
	client->deadline_us = AT_ONCE;
}

enum omnimodbus_result omnimodbus_client_start(struct omnimodbus_client *client,
					       const struct omnimodbus_request *request)
{
	if (client == NULL || client->transport == NULL || request == NULL) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	if (client->phase != IDLE) {
		return OMNIMODBUS_ERROR_BUSY;
	}
	client->pdu_length = build_pdu(request_pdu(client), request);
	request_pdu(client)[-1] = request->unit;
	client->transaction =
		request->set_transaction ? request->transaction : client->next_transaction;
	if (client->pdu_length == 0U || !finish_frame(client)) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	if (!request->set_transaction) {
		client->next_transaction++;
	}
	client->chosen = request->set_transaction;
	client->reconnected = false;
	client->retries_left = client->settings.retries;
	client->raw = request->raw != NULL;
	client->registers = request->registers;
	client->bits = request->bits;
	client->reply = request->reply;
	client->reply_length = request->reply_length;
	begin_exchange(client);
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result finish(struct omnimodbus_client *client,
				     enum omnimodbus_result result)
{
	client->phase = IDLE;
	return result;
}

/* Receives up to the end of one frame. frame->pdu is NULL when the frame needs more bytes. */
static enum omnimodbus_result receive_frame(struct omnimodbus_client *client, uint64_t now_us,
					    struct omnimodbus_tcp_frame *frame)
{
	const struct omnimodbus_transport *transport = client->transport;
	uint8_t bytes[OMNIMODBUS_TCP_FRAME_MAX];
	enum omnimodbus_result result;

	*frame = (struct omnimodbus_tcp_frame){0};
	do {
		struct omnimodbus_received received = {0};
		const uint8_t *data = bytes;
		size_t length;

		/* Never asks for a byte of the next frame, so that it stays in the system. */
		result = transport->ops->receive(transport->context, CHANNEL, bytes,
						 omnimodbus_tcp_decoder_missing(&client->decoder),
						 &received);
		if (result != OMNIMODBUS_OK || received.count == 0U) {
			return result;
		}
		if (!client->in_message) {
			client->in_message = true;
			client->message_start_us = now_us;
		}
		client->last_byte_us = now_us;
		length = received.count;
		result = omnimodbus_tcp_decode(&client->decoder, &data, &length, frame);
	} while (result == OMNIMODBUS_OK && frame->pdu == NULL);
	if (result == OMNIMODBUS_OK) {
		client->in_message = false;
	}
	return result;
}

static bool is_exception(enum omnimodbus_result result)
{
	return (unsigned int)result >= 1U && (unsigned int)result <= EXCEPTION_CODE_MAX;
}

/* Checks a raw reply as far as the function code. */
static enum omnimodbus_result check_raw_reply(uint8_t function, const uint8_t *pdu,
					      size_t pdu_length)
{
	if (pdu[0] == function) {
		return OMNIMODBUS_OK;
	}
	if (pdu[0] != (function | OMNIMODBUS_EXCEPTION_FLAG)) {
		return OMNIMODBUS_ERROR_FUNCTION_MISMATCH;
	}
	if (pdu_length != EXCEPTION_REPLY_LENGTH || pdu[1] == 0U || pdu[1] > EXCEPTION_CODE_MAX) {
		return OMNIMODBUS_ERROR_MALFORMED;
	}
	return (enum omnimodbus_result)pdu[1];
}

/* Checks the reply and hands out its data. */
static enum omnimodbus_result take_reply(struct omnimodbus_client *client, const uint8_t *pdu,
					 size_t pdu_length)
{
	const uint8_t *request = request_pdu(client);
	const uint8_t *data;
	enum omnimodbus_result result;

	if (client->raw) {
		result = check_raw_reply(request[0], pdu, pdu_length);
		if (result == OMNIMODBUS_OK) {
			memcpy(client->reply, pdu, pdu_length);
			*client->reply_length = pdu_length;
		}
		return result;
	}
	result = omnimodbus_reply_check(request, client->pdu_length, pdu, pdu_length, &data);
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	switch (request[0]) {
	case OMNIMODBUS_READ_COILS:
	case OMNIMODBUS_READ_DISCRETE_INPUTS:
		omnimodbus_copy_bits(client->bits, data, (size_t)request[3] << 8 | request[4]);
		break;
	case OMNIMODBUS_READ_HOLDING_REGISTERS:
	case OMNIMODBUS_READ_INPUT_REGISTERS:
	case OMNIMODBUS_READ_WRITE_REGISTERS:
		omnimodbus_get_registers(client->registers, data, pdu[1] / 2U);
		break;
	case OMNIMODBUS_REPORT_SERVER_ID:
		memcpy(client->reply, data, pdu[1]);
		*client->reply_length = pdu[1];
		break;
	default:
		break;
	}
	return OMNIMODBUS_OK;
}

static bool may_connect(const struct omnimodbus_client *client)
{
	return client->settings.reconnect && !client->reconnected;
}

/* The request failed. Starts it again if the settings allow it, else ends it. */
static enum omnimodbus_result fail(struct omnimodbus_client *client, enum omnimodbus_result result)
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
		/* Each repetition has a new identifier, also when the chosen one was the next. */
		if (client->next_transaction == client->transaction) {
			client->next_transaction++;
		}
		client->chosen = false;
		client->transaction = client->next_transaction++;
		(void)finish_frame(client);
	} else if (result == OMNIMODBUS_ERROR_TIMEOUT) {
		/* A new connection would need the same time once more. */
		return finish(client, result);
	}
	begin_exchange(client);
	return OMNIMODBUS_PENDING;
}

/* Fails the request and closes the connection, which is of no use any more. */
static enum omnimodbus_result fail_and_close(struct omnimodbus_client *client,
					     enum omnimodbus_result result)
{
	if (client->in_message) {
		trace(client, false, result, client->decoder.buffer, client->decoder.length);
	}
	close_connection(client);
	return fail(client, result);
}

/* Each of these goes on with one phase. OMNIMODBUS_PENDING: the phase waits, or the next one has
 * begun. What has happened counts before the time: a program may step late. */

static enum omnimodbus_result step_connecting(struct omnimodbus_client *client, uint64_t now_us)
{
	enum omnimodbus_result result;

	if (client->connection == CLOSED && may_connect(client)) {
		client->reconnected = true;
	} else if (client->connection == CLOSED) {
		result = client->failure != OMNIMODBUS_OK ? client->failure
							  : OMNIMODBUS_ERROR_CLOSED;
		client->failure = OMNIMODBUS_OK;
		return finish(client, result);
	}
	if (client->deadline_us == AT_ONCE) {
		client->deadline_us = after(now_us, client->settings.connect_ms, CONNECT_MS);
	}
	result = try_open(client);
	if (result == OMNIMODBUS_PENDING) {
		return now_us < client->deadline_us
			       ? OMNIMODBUS_PENDING
			       : fail_and_close(client, OMNIMODBUS_ERROR_TIMEOUT);
	}
	if (result != OMNIMODBUS_OK) {
		return fail(client, result);
	}
	client->phase = CLEARING;
	client->deadline_us = AT_ONCE;
	return OMNIMODBUS_PENDING;
}

/* How long the request takes on a serial line. */
static uint64_t time_on_line(const struct omnimodbus_client *client)
{
	return (uint64_t)client->frame_length * client->transport->character_us;
}

/* Drops bytes that belong to no request. More of the same may still be on its way. */
static void drop_from_line(struct omnimodbus_client *client,
			   const struct omnimodbus_received *received,
			   enum omnimodbus_result reason)
{
	if (received->count > 0U || received->damaged) {
		trace(client, false, reason, client->decoder.buffer, received->count);
		client->last_byte_us = received->last_byte_us;
		client->unsettled = true;
	}
}

/* The same as step_clearing() for a serial line, which must also be silent before a request (MSL
 * 2.5.1.1). */
static enum omnimodbus_result step_clearing_line(struct omnimodbus_client *client, uint64_t now_us)
{
	const struct omnimodbus_transport *transport = client->transport;
	struct omnimodbus_received received = {0};
	enum omnimodbus_result result =
		transport->ops->receive(transport->context, CHANNEL, client->decoder.buffer,
					OMNIMODBUS_RTU_FRAME_MAX, &received);
	uint64_t free_us;

	if (client->deadline_us == AT_ONCE) {
		const uint64_t start_us = later(now_us, client->quiet_until_us);

		/* Also enough for the silence itself when the time for a reply is very short. */
		client->limit_us = later(after(start_us, client->settings.reply_ms, REPLY_MS),
					 start_us + 2U * (uint64_t)transport->piece_gap_us);
	}
	if (result != OMNIMODBUS_OK) {
		return fail_and_close(client, result);
	}
	drop_from_line(client, &received, OMNIMODBUS_ERROR_TIMEOUT);
	if (now_us >= client->limit_us) {
		return fail(client, OMNIMODBUS_ERROR_TIMEOUT);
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
		return OMNIMODBUS_PENDING;
	}
	client->deadline_us = free_us < client->limit_us ? free_us : client->limit_us;
	return OMNIMODBUS_PENDING;
}

static enum omnimodbus_result step_clearing(struct omnimodbus_client *client, uint64_t now_us)
{
	struct omnimodbus_tcp_frame frame;
	enum omnimodbus_result result = receive_frame(client, now_us, &frame);

	if (client->deadline_us == AT_ONCE) {
		client->deadline_us = after(now_us, client->settings.reply_ms, REPLY_MS);
	}
	if (result != OMNIMODBUS_OK) {
		return fail_and_close(client, result);
	}
	if (frame.pdu == NULL) {
		/* A first part of a late reply may stay in the decoder; the rest completes it. */
		client->phase = SENDING;
		return OMNIMODBUS_PENDING;
	}
	trace_received(client, OMNIMODBUS_ERROR_TIMEOUT, &frame);
	/* One message for each step. */
	return now_us < client->deadline_us ? OMNIMODBUS_PENDING
					    : fail_and_close(client, OMNIMODBUS_ERROR_TIMEOUT);
}

static enum omnimodbus_result step_sending(struct omnimodbus_client *client, uint64_t now_us)
{
	const struct omnimodbus_transport *transport = client->transport;
	size_t count = 0U;
	enum omnimodbus_result result =
		transport->ops->send(transport->context, CHANNEL, &client->frame[client->sent],
				     client->frame_length - client->sent, &count);

	if (result != OMNIMODBUS_OK) {
		return fail_and_close(client, result);
	}
	client->sent += count;
	if (client->sent == client->frame_length) {
		trace(client, true, OMNIMODBUS_OK, client->frame, client->frame_length);
		client->phase = LEAVING;
		client->echo_open = client->transport->local_echo;
		client->echo_wrong = false;
		client->deadline_us = now_us + time_on_line(client);
		client->limit_us =
			after(client->deadline_us, client->settings.reply_ms, REPLY_MS);
		return OMNIMODBUS_PENDING;
	}
	/* The server has a part of the request, and the next one would continue it. */
	return now_us < client->deadline_us ? OMNIMODBUS_PENDING
					    : fail_and_close(client, OMNIMODBUS_ERROR_TIMEOUT);
}

/* How many bytes the echo or the reply still needs, or could have. */
static size_t missing_on_line(const struct omnimodbus_client *client)
{
	const struct omnimodbus_tcp_decoder *message = &client->decoder;
	size_t missing;

	if (client->echo_open) {
		return client->frame_length - message->length;
	}
	missing = omnimodbus_rtu_reply_missing(message->buffer, message->length);
	return missing == OMNIMODBUS_RTU_LENGTH_UNKNOWN ? OMNIMODBUS_RTU_FRAME_MAX - message->length
							: missing;
}

/* Receives up to the end of the echo or of the reply, but no byte of what follows. *missing is 0
 * at this end. OMNIMODBUS_ERROR_LINE: a damaged character or a wrong echo. */
static enum omnimodbus_result receive_on_line(struct omnimodbus_client *client, size_t *missing)
{
	const struct omnimodbus_transport *transport = client->transport;
	struct omnimodbus_tcp_decoder *message = &client->decoder;

	while ((*missing = missing_on_line(client)) > 0U) {
		struct omnimodbus_received received = {0};
		enum omnimodbus_result result = transport->ops->receive(
			transport->context, CHANNEL, &message->buffer[message->length], *missing,
			&received);

		if (result != OMNIMODBUS_OK || (received.count == 0U && !received.damaged)) {
			return result;
		}
		message->length += received.count;
		client->in_message = true;
		client->last_byte_us = received.last_byte_us;
		if (received.damaged ||
		    (client->echo_open &&
		     memcmp(message->buffer, client->frame, message->length) != 0)) {
			return OMNIMODBUS_ERROR_LINE;
		}
	}
	return OMNIMODBUS_OK;
}

/* Whether the request has left. On a serial line without an echo, what came before that is no reply,
 * so it is dropped. The order matters: bytes that were read before sent() was false came too early,
 * but when it is true, they can be the start of the reply, and stay. After many bytes, the next step
 * goes on, and it comes at once, because received bytes end the wait. */
static enum omnimodbus_result has_left(struct omnimodbus_client *client, bool *left)
{
	const struct omnimodbus_transport *transport = client->transport;
	struct omnimodbus_received received = {0};
	unsigned int rounds = 0U;

	do {
		if (is_serial(client) && !transport->local_echo) {
			enum omnimodbus_result result = transport->ops->receive(
				transport->context, CHANNEL, client->decoder.buffer,
				omnimodbus_rtu_reply_missing(client->decoder.buffer, 0U),
				&received);

			if (result != OMNIMODBUS_OK) {
				return result;
			}
		}
		*left = transport->ops->sent(transport->context, CHANNEL);
		if (!*left || received.damaged || is_broadcast(client)) {
			drop_from_line(client, &received, OMNIMODBUS_ERROR_TIMEOUT);
		} else if (received.count > 0U) {
			client->decoder.length = received.count;
			client->in_message = true;
		}
		rounds++;
	} while (!*left && (received.count > 0U || received.damaged) && rounds < EARLY_ROUNDS);
	return OMNIMODBUS_OK;
}

/* The echo is taken while the request still leaves, because the port may hold less than a frame. What
 * comes behind the echo stays in the system. After an error, the request must leave first. */
static enum omnimodbus_result take_echo(struct omnimodbus_client *client)
{
	size_t missing;
	enum omnimodbus_result result;

	if (!client->echo_open || client->echo_wrong) {
		return OMNIMODBUS_OK;
	}
	result = receive_on_line(client, &missing);
	client->echo_wrong = result == OMNIMODBUS_ERROR_LINE;
	return client->echo_wrong ? OMNIMODBUS_OK : result;
}

static enum omnimodbus_result step_leaving(struct omnimodbus_client *client, uint64_t now_us)
{
	bool left;
	enum omnimodbus_result result = take_echo(client);

	if (result == OMNIMODBUS_OK) {
		result = has_left(client, &left);
	}
	if (result != OMNIMODBUS_OK) {
		return fail_and_close(client, result);
	}
	if (!left) {
		if (now_us >= client->limit_us) {
			/* The request could still leave at any time; closing discards it. */
			return fail_and_close(client, OMNIMODBUS_ERROR_TIMEOUT);
		}
		if (now_us >= client->deadline_us) {
			client->deadline_us = now_us + SENT_AGAIN_US;
		}
		return OMNIMODBUS_PENDING;
	}
	client->phase = RECEIVING;
	if (is_serial(client)) {
		client->last_byte_us = now_us;
	}
	client->reply_deadline_us =
		is_broadcast(client) ? after(now_us, client->settings.broadcast_ms, BROADCAST_MS)
				     : after(now_us, client->settings.reply_ms, REPLY_MS);
	return OMNIMODBUS_PENDING;
}

/* When the message that has begun must end or go on. */
static uint64_t message_deadline(const struct omnimodbus_client *client)
{
	uint64_t whole = after(client->message_start_us, client->settings.whole_reply_ms,
			       WHOLE_REPLY_MS);
	uint64_t gap = after(client->last_byte_us, client->settings.reply_gap_ms, 0U);

	if (client->overtime_end_us != 0U && client->overtime_end_us < whole) {
		whole = client->overtime_end_us;
	}
	return client->settings.reply_gap_ms != 0U && gap < whole ? gap : whole;
}

/* After a late reply to another request, when the time for the reply is over. The program may have
 * stepped late, and the right reply may wait behind the late one. So the next step looks once more,
 * but not for ever: late replies may come faster than the steps. */
static bool may_look_once_more(struct omnimodbus_client *client, uint64_t now_us)
{
	if (client->overtime_end_us == 0U) {
		client->overtime_end_us =
			after(now_us, client->settings.whole_reply_ms, WHOLE_REPLY_MS);
	}
	return now_us < client->overtime_end_us;
}

static enum omnimodbus_result step_receiving(struct omnimodbus_client *client, uint64_t now_us)
{
	struct omnimodbus_tcp_frame frame;
	enum omnimodbus_result result = receive_frame(client, now_us, &frame);

	if (result != OMNIMODBUS_OK) {
		return fail_and_close(client, result);
	}
	if (omnimodbus_tcp_reply_matches(&frame, client->transaction)) {
		bool valid;

		result = take_reply(client, frame.pdu, frame.pdu_length);
		valid = result == OMNIMODBUS_OK || is_exception(result);
		trace_received(client, valid ? OMNIMODBUS_OK : result, &frame);
		return valid ? finish(client, result) : fail(client, result);
	}
	if (frame.pdu != NULL) {
		trace_received(client, OMNIMODBUS_ERROR_TIMEOUT, &frame);
		if (now_us >= client->reply_deadline_us && may_look_once_more(client, now_us)) {
			client->deadline_us = AT_ONCE;
			return OMNIMODBUS_PENDING;
		}
	}
	client->deadline_us =
		client->in_message ? message_deadline(client) : client->reply_deadline_us;
	if (now_us < client->deadline_us) {
		return OMNIMODBUS_PENDING;
	}
	/* After a part of a reply, nobody knows when the rest comes. Without one, the transaction
	 * identifier tells a late reply apart, so the connection is still good (MTG 4.4.1.3). A
	 * chosen identifier does not: the automatic ones may meet it again. */
	return client->in_message || client->chosen
		       ? fail_and_close(client, OMNIMODBUS_ERROR_TIMEOUT)
		       : fail(client, OMNIMODBUS_ERROR_TIMEOUT);
}

/* The request fails because of what came on the serial line. RTU has no transaction identifier, so
 * nothing may be sent while the right reply can still come (MSL 2.4.1). */
static enum omnimodbus_result fail_on_line(struct omnimodbus_client *client,
					   enum omnimodbus_result result)
{
	trace(client, false, result, client->decoder.buffer, client->decoder.length);
	end_message(client);
	client->quiet_until_us = client->reply_deadline_us;
	client->unsettled = true;
	return fail(client, result);
}

/* A frame has ended. */
static enum omnimodbus_result take_from_line(struct omnimodbus_client *client, uint64_t now_us)
{
	const uint8_t *pdu;
	size_t pdu_length;
	enum omnimodbus_result result =
		omnimodbus_rtu_reply_check(client->decoder.buffer, client->decoder.length,
					   client->frame[0], &pdu, &pdu_length);

	if (result == OMNIMODBUS_ERROR_UNIT_MISMATCH) {
		/* The wait goes on (MSL 2.4.1), and the right reply may be there already. */
		trace(client, false, result, client->decoder.buffer, client->decoder.length);
		end_message(client);
		client->other_unit = true;
		client->unsettled = true;
		client->deadline_us = AT_ONCE;
		return now_us < client->reply_deadline_us || may_look_once_more(client, now_us)
			       ? OMNIMODBUS_PENDING
			       : fail(client, result);
	}
	if (result == OMNIMODBUS_OK) {
		result = take_reply(client, pdu, pdu_length);
	}
	if (result != OMNIMODBUS_OK && !is_exception(result)) {
		return fail_on_line(client, result);
	}
	trace(client, false, OMNIMODBUS_OK, client->decoder.buffer, client->decoder.length);
	end_message(client);
	client->unsettled = false;
	return finish(client, result);
}

/* The wait after a broadcast. No slave replies, so every byte is dropped. */
static enum omnimodbus_result step_after_broadcast(struct omnimodbus_client *client,
						   uint64_t now_us)
{
	const struct omnimodbus_transport *transport = client->transport;
	struct omnimodbus_received received = {0};
	enum omnimodbus_result result =
		transport->ops->receive(transport->context, CHANNEL, client->decoder.buffer,
					OMNIMODBUS_RTU_FRAME_MAX, &received);

	if (result != OMNIMODBUS_OK) {
		return fail_and_close(client, result);
	}
	drop_from_line(client, &received, OMNIMODBUS_ERROR_UNIT_MISMATCH);
	client->deadline_us = client->reply_deadline_us;
	if (now_us < client->deadline_us) {
		return OMNIMODBUS_PENDING;
	}
	if (client->raw) {
		*client->reply_length = 0U;
	}
	return finish(client, OMNIMODBUS_OK);
}

static enum omnimodbus_result step_receiving_line(struct omnimodbus_client *client, uint64_t now_us)
{
	size_t missing;
	enum omnimodbus_result result;

	if (!client->echo_open && is_broadcast(client)) {
		return step_after_broadcast(client, now_us);
	}
	result = client->echo_open && client->echo_wrong ? OMNIMODBUS_ERROR_LINE
							 : receive_on_line(client, &missing);
	if (result == OMNIMODBUS_ERROR_LINE) {
		return fail_on_line(client, result);
	}
	if (result != OMNIMODBUS_OK) {
		return fail_and_close(client, result);
	}
	if (missing > 0U && client->in_message) {
		client->deadline_us = client->last_byte_us + client->transport->piece_gap_us;
		if (now_us < client->deadline_us && client->overtime_end_us != 0U) {
			/* After a frame of another unit, the next one gets no time of its own. */
			if (now_us >= client->overtime_end_us) {
				return fail_on_line(client, OMNIMODBUS_ERROR_UNIT_MISMATCH);
			}
			if (client->overtime_end_us < client->deadline_us) {
				client->deadline_us = client->overtime_end_us;
			}
		}
		if (now_us < client->deadline_us) {
			return OMNIMODBUS_PENDING;
		}
		if (client->echo_open) {
			return fail_on_line(client, OMNIMODBUS_ERROR_LINE);
		}
		/* Only a reply of unknown length ends at a pause. */
		if (omnimodbus_rtu_reply_missing(client->decoder.buffer, client->decoder.length) !=
		    OMNIMODBUS_RTU_LENGTH_UNKNOWN) {
			return fail_on_line(client, OMNIMODBUS_ERROR_MALFORMED);
		}
		return take_from_line(client, now_us);
	}
	if (missing > 0U) {
		client->deadline_us = client->reply_deadline_us;
		if (now_us < client->deadline_us) {
			return OMNIMODBUS_PENDING;
		}
		if (is_broadcast(client)) {
			/* Without its echo. Nobody would reply either, so this is no error. */
			client->echo_open = false;
			return step_after_broadcast(client, now_us);
		}
		return fail(client, client->other_unit ? OMNIMODBUS_ERROR_UNIT_MISMATCH
						       : OMNIMODBUS_ERROR_TIMEOUT);
	}
	if (client->echo_open) {
		client->echo_open = false;
		end_message(client);
		client->deadline_us = AT_ONCE;
		return OMNIMODBUS_PENDING;
	}
	return take_from_line(client, now_us);
}

/* What a phase waits for. A serial port can almost always take bytes, so only SENDING wants that. */
static unsigned int events_of(const struct omnimodbus_client *client)
{
	switch (client->phase) {
	case CONNECTING:
	case SENDING:
		return OMNIMODBUS_WANT_SEND;
	case CLEARING:
		return is_serial(client) ? OMNIMODBUS_WANT_RECEIVE
					 : OMNIMODBUS_WANT_RECEIVE | OMNIMODBUS_WANT_SEND;
	case LEAVING:
		/* What comes behind the echo stays in the system until the request has left. */
		return client->echo_open &&
				       (client->echo_wrong || missing_on_line(client) == 0U)
			       ? 0U
			       : OMNIMODBUS_WANT_RECEIVE;
	case RECEIVING:
		return OMNIMODBUS_WANT_RECEIVE;
	default:
		return 0U;
	}
}

enum omnimodbus_result omnimodbus_client_step(struct omnimodbus_client *client)
{
	const struct omnimodbus_transport *transport = client->transport;
	enum omnimodbus_result result;
	uint64_t now_us;
	bool serial;
	int phase;

	if (client->phase == IDLE) {
		return OMNIMODBUS_ERROR_ARGUMENT;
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
		} else if (phase == LEAVING) {
			result = step_leaving(client, now_us);
		} else {
			result = serial ? step_receiving_line(client, now_us)
					: step_receiving(client, now_us);
		}
	} while (result == OMNIMODBUS_PENDING && client->phase > phase);
	transport->ops->want(transport->context, CHANNEL,
			     result == OMNIMODBUS_PENDING ? events_of(client) : 0U);
	return result;
}

uint64_t omnimodbus_client_deadline(const struct omnimodbus_client *client)
{
	uint64_t step_us;

	if (client->phase == IDLE) {
		return OMNIMODBUS_NEVER;
	}
	step_us = client->transport->step_us;
	return step_us != 0U && step_us < client->deadline_us ? step_us : client->deadline_us;
}

/* The blocking form. */
static enum omnimodbus_result run(struct omnimodbus_client *client,
				  const struct omnimodbus_request *request)
{
	enum omnimodbus_result result = omnimodbus_client_start(client, request);

	if (result != OMNIMODBUS_OK) {
		return result;
	}
	while ((result = omnimodbus_client_step(client)) == OMNIMODBUS_PENDING) {
		const struct omnimodbus_transport *transport = client->transport;

		transport->ops->wait(transport->context, omnimodbus_client_deadline(client));
	}
	return result;
}

enum omnimodbus_result omnimodbus_read_coils(struct omnimodbus_client *client, uint8_t unit,
					     uint16_t address, uint16_t quantity, uint8_t *bits)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_READ_COILS,
						   .address = address,
						   .quantity = quantity,
						   .bits = bits};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_read_discrete_inputs(struct omnimodbus_client *client,
						       uint8_t unit, uint16_t address,
						       uint16_t quantity, uint8_t *bits)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_READ_DISCRETE_INPUTS,
						   .address = address,
						   .quantity = quantity,
						   .bits = bits};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_read_holding_registers(struct omnimodbus_client *client,
							 uint8_t unit, uint16_t address,
							 uint16_t quantity, uint16_t *registers)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						   .address = address,
						   .quantity = quantity,
						   .registers = registers};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_read_input_registers(struct omnimodbus_client *client,
						       uint8_t unit, uint16_t address,
						       uint16_t quantity, uint16_t *registers)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_READ_INPUT_REGISTERS,
						   .address = address,
						   .quantity = quantity,
						   .registers = registers};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_write_coil(struct omnimodbus_client *client, uint8_t unit,
					     uint16_t address, bool on)
{
	const uint8_t bit = on ? 1U : 0U;
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_WRITE_SINGLE_COIL,
						   .address = address,
						   .write_bits = &bit};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_write_register(struct omnimodbus_client *client, uint8_t unit,
						 uint16_t address, uint16_t value)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_WRITE_SINGLE_REGISTER,
						   .address = address,
						   .write_registers = &value};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_write_coils(struct omnimodbus_client *client, uint8_t unit,
					      uint16_t address, uint16_t quantity,
					      const uint8_t *bits)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_WRITE_MULTIPLE_COILS,
						   .address = address,
						   .quantity = quantity,
						   .write_bits = bits};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_write_registers(struct omnimodbus_client *client, uint8_t unit,
						  uint16_t address, uint16_t quantity,
						  const uint16_t *registers)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_WRITE_MULTIPLE_REGISTERS,
						   .address = address,
						   .quantity = quantity,
						   .write_registers = registers};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_report_server_id(struct omnimodbus_client *client, uint8_t unit,
						   uint8_t *data, size_t size, size_t *length)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_REPORT_SERVER_ID,
						   .reply = data,
						   .reply_size = size,
						   .reply_length = length};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_mask_write_register(struct omnimodbus_client *client,
						      uint8_t unit, uint16_t address,
						      uint16_t and_mask, uint16_t or_mask)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_MASK_WRITE_REGISTER,
						   .address = address,
						   .and_mask = and_mask,
						   .or_mask = or_mask};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_write_read_registers(struct omnimodbus_client *client,
						       uint8_t unit, uint16_t write_address,
						       uint16_t write_quantity,
						       const uint16_t *write_registers,
						       uint16_t read_address,
						       uint16_t read_quantity, uint16_t *registers)
{
	const struct omnimodbus_request request = {.unit = unit,
						   .function = OMNIMODBUS_READ_WRITE_REGISTERS,
						   .address = read_address,
						   .quantity = read_quantity,
						   .write_address = write_address,
						   .write_quantity = write_quantity,
						   .write_registers = write_registers,
						   .registers = registers};

	return run(client, &request);
}

enum omnimodbus_result omnimodbus_raw_request(struct omnimodbus_client *client, uint8_t unit,
					      const uint8_t *request, size_t request_length,
					      uint8_t *reply, size_t reply_size,
					      size_t *reply_length)
{
	const struct omnimodbus_request raw = {.unit = unit,
					       .raw = request,
					       .raw_length = request_length,
					       .reply = reply,
					       .reply_size = reply_size,
					       .reply_length = reply_length};

	return run(client, &raw);
}
