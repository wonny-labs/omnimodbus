/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The client: one open request on one connection. The header states the contract.
 *
 * A request passes the phases below in their order. A step goes on from phase to phase until
 * nothing more can happen without waiting.
 */
#include <omnimodbus/client.h>

#include <string.h>

#define CHANNEL 0U

#define CONNECT_MS     5000U
#define REPLY_MS       1000U
#define WHOLE_REPLY_MS 5000U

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
	CLEARING, /* takes what came before the request, such as late replies */
	SENDING,
	RECEIVING,
};

/* The deadline of a phase that has not begun: step at once. */
#define AT_ONCE 0U

static uint64_t after(uint64_t start_us, uint32_t ms, uint32_t default_ms)
{
	return start_us + (uint64_t)(ms != 0U ? ms : default_ms) * 1000U;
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

static enum omb_result try_open(struct omb_client *client)
{
	const struct omb_transport *transport = client->transport;
	enum omb_result result = transport->ops->open(transport->context);

	if (result == OMB_OK) {
		client->connection = OPEN;
	} else if (result == OMB_PENDING) {
		client->connection = OPENING;
	} else {
		client->connection = CLOSED;
	}
	return result;
}

static void close_connection(struct omb_client *client)
{
	const struct omb_transport *transport = client->transport;

	if (client->connection != CLOSED) {
		transport->ops->close(transport->context, CHANNEL);
		client->connection = CLOSED;
	}
	client->decoder = (struct omb_tcp_decoder){0};
	client->in_message = false;
}

enum omb_result omb_client_open(struct omb_client *client, struct omb_transport *transport,
				const struct omb_client_settings *settings)
{
	enum omb_result result;

	if (client == NULL || transport == NULL || transport->ops == NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	if (transport->framing != OMB_FRAMING_TCP) {
		return OMB_ERROR_NOT_SUPPORTED;
	}
	/* A server's transport listens; it does not connect. */
	if (transport->ops->accept != NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	*client = (struct omb_client){.transport = transport};
	if (settings != NULL) {
		client->settings = *settings;
	}
	result = try_open(client);
	client->failure = result == OMB_PENDING ? OMB_OK : result;
	return OMB_OK;
}

void omb_client_close(struct omb_client *client)
{
	const struct omb_transport *transport = client->transport;

	if (transport != NULL) {
		close_connection(client);
		/* A connection that had ended before keeps what the open request waited for. */
		transport->ops->want(transport->context, CHANNEL, 0U);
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
		if (!has_reply || request->raw_length == 0U || request->raw_length > OMB_PDU_MAX ||
		    request->raw[0] == 0U || request->raw[0] > FUNCTION_MAX) {
			return 0U;
		}
		memcpy(pdu, request->raw, request->raw_length);
		return request->raw_length;
	}
	switch (function) {
	case OMB_READ_COILS:
	case OMB_READ_DISCRETE_INPUTS:
		return request->bits == NULL ? 0U
					     : omb_request_read(pdu, size, function, address,
								request->quantity);
	case OMB_READ_HOLDING_REGISTERS:
	case OMB_READ_INPUT_REGISTERS:
		return request->registers == NULL ? 0U
						  : omb_request_read(pdu, size, function, address,
								     request->quantity);
	case OMB_WRITE_SINGLE_COIL:
	case OMB_WRITE_MULTIPLE_COILS:
		if (request->write_bits == NULL) {
			return 0U;
		}
		return omb_request_write_coils(
			pdu, size, function, address,
			function == OMB_WRITE_SINGLE_COIL ? 1U : request->quantity,
			request->write_bits);
	case OMB_WRITE_SINGLE_REGISTER:
	case OMB_WRITE_MULTIPLE_REGISTERS:
		if (request->write_registers == NULL) {
			return 0U;
		}
		return omb_request_write_registers(
			pdu, size, function, address,
			function == OMB_WRITE_SINGLE_REGISTER ? 1U : request->quantity,
			request->write_registers);
	case OMB_REPORT_SERVER_ID:
		return has_reply ? omb_request_report_server_id(pdu, size) : 0U;
	case OMB_MASK_WRITE_REGISTER:
		return omb_request_mask_write_register(pdu, size, address, request->and_mask,
						       request->or_mask);
	case OMB_READ_WRITE_REGISTERS:
		if (request->write_registers == NULL || request->registers == NULL) {
			return 0U;
		}
		return omb_request_write_read_registers(
			pdu, size, request->write_address, request->write_quantity,
			request->write_registers, address, request->quantity);
	default:
		return 0U;
	}
}

/* Sends the request, which is in frame, from its start, with the identifier in transaction. */
static void begin_exchange(struct omb_client *client)
{
	(void)omb_tcp_frame_finish(client->frame, sizeof(client->frame), client->transaction,
				   client->frame[OMB_TCP_HEADER_LENGTH - 1U],
				   client->frame_length - OMB_TCP_HEADER_LENGTH);
	client->sent = 0U;
	client->overtime_end_us = 0U;
	client->phase = client->connection == OPEN ? CLEARING : CONNECTING;
	client->deadline_us = AT_ONCE;
}

enum omb_result omb_client_start(struct omb_client *client, const struct omb_request *request)
{
	size_t pdu_length;

	if (client == NULL || client->transport == NULL || request == NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	if (client->phase != IDLE) {
		return OMB_ERROR_BUSY;
	}
	pdu_length = build_pdu(&client->frame[OMB_TCP_HEADER_LENGTH], request);
	if (pdu_length == 0U) {
		return OMB_ERROR_ARGUMENT;
	}
	client->frame_length = OMB_TCP_HEADER_LENGTH + pdu_length;
	client->frame[OMB_TCP_HEADER_LENGTH - 1U] = request->unit;
	client->chosen = request->set_transaction;
	client->transaction =
		request->set_transaction ? request->transaction : client->next_transaction++;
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

static enum omb_result finish(struct omb_client *client, enum omb_result result)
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
						 omb_tcp_decoder_missing(&client->decoder),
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
		result = omb_tcp_decode(&client->decoder, &data, &length, frame);
	} while (result == OMB_OK && frame->pdu == NULL);
	if (result == OMB_OK) {
		client->in_message = false;
	}
	return result;
}

static bool is_exception(enum omb_result result)
{
	return (unsigned int)result >= 1U && (unsigned int)result <= EXCEPTION_CODE_MAX;
}

/* Checks a raw reply as far as the function code. */
static enum omb_result check_raw_reply(uint8_t function, const struct omb_tcp_frame *reply)
{
	if (reply->pdu[0] == function) {
		return OMB_OK;
	}
	if (reply->pdu[0] != (function | OMB_EXCEPTION_FLAG)) {
		return OMB_ERROR_FUNCTION_MISMATCH;
	}
	if (reply->pdu_length != EXCEPTION_REPLY_LENGTH || reply->pdu[1] == 0U ||
	    reply->pdu[1] > EXCEPTION_CODE_MAX) {
		return OMB_ERROR_MALFORMED;
	}
	return (enum omb_result)reply->pdu[1];
}

/* Checks the reply and hands out its data. */
static enum omb_result take_reply(struct omb_client *client, const struct omb_tcp_frame *reply)
{
	const uint8_t *request = &client->frame[OMB_TCP_HEADER_LENGTH];
	const uint8_t *data;
	enum omb_result result;

	if (client->raw) {
		result = check_raw_reply(request[0], reply);
		if (result == OMB_OK) {
			memcpy(client->reply, reply->pdu, reply->pdu_length);
			*client->reply_length = reply->pdu_length;
		}
		return result;
	}
	result = omb_reply_check(request, client->frame_length - OMB_TCP_HEADER_LENGTH, reply->pdu,
				 reply->pdu_length, &data);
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
	case OMB_READ_WRITE_REGISTERS:
		omb_get_registers(client->registers, data, reply->pdu[1] / 2U);
		break;
	case OMB_REPORT_SERVER_ID:
		memcpy(client->reply, data, reply->pdu[1]);
		*client->reply_length = reply->pdu[1];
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
		/* Each repetition has a new identifier, also when the chosen one was the next. */
		if (client->next_transaction == client->transaction) {
			client->next_transaction++;
		}
		client->chosen = false;
		client->transaction = client->next_transaction++;
	} else if (result == OMB_ERROR_TIMEOUT) {
		/* A new connection would need the same time once more. */
		return finish(client, result);
	}
	begin_exchange(client);
	return OMB_PENDING;
}

/* Fails the request and closes the connection, which is of no use any more. */
static enum omb_result fail_and_close(struct omb_client *client, enum omb_result result)
{
	if (client->in_message) {
		trace(client, false, result, client->decoder.buffer, client->decoder.length);
	}
	close_connection(client);
	return fail(client, result);
}

/* Each of these goes on with one phase. OMB_PENDING: the phase waits, or the next one has begun.
 * What has happened counts before the time: a program may step late. */

static enum omb_result step_connecting(struct omb_client *client, uint64_t now_us)
{
	enum omb_result result;

	if (client->connection == CLOSED && may_connect(client)) {
		client->reconnected = true;
	} else if (client->connection == CLOSED) {
		result = client->failure != OMB_OK ? client->failure : OMB_ERROR_CLOSED;
		client->failure = OMB_OK;
		return finish(client, result);
	}
	if (client->deadline_us == AT_ONCE) {
		client->deadline_us = after(now_us, client->settings.connect_ms, CONNECT_MS);
	}
	result = try_open(client);
	if (result == OMB_PENDING) {
		return now_us < client->deadline_us ? OMB_PENDING
						    : fail_and_close(client, OMB_ERROR_TIMEOUT);
	}
	if (result != OMB_OK) {
		return fail(client, result);
	}
	client->phase = CLEARING;
	client->deadline_us = AT_ONCE;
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
	enum omb_result result = transport->ops->send(transport->context, CHANNEL,
						      &client->frame[client->sent],
						      client->frame_length - client->sent, &count);

	if (result != OMB_OK) {
		return fail_and_close(client, result);
	}
	client->sent += count;
	if (client->sent == client->frame_length) {
		trace(client, true, OMB_OK, client->frame, client->frame_length);
		client->phase = RECEIVING;
		client->reply_deadline_us = after(now_us, client->settings.reply_ms, REPLY_MS);
		return OMB_PENDING;
	}
	/* The server has a part of the request, and the next one would continue it. */
	return now_us < client->deadline_us ? OMB_PENDING
					    : fail_and_close(client, OMB_ERROR_TIMEOUT);
}

/* When the message that has begun must end or go on. */
static uint64_t message_deadline(const struct omb_client *client)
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
static bool may_look_once_more(struct omb_client *client, uint64_t now_us)
{
	if (client->overtime_end_us == 0U) {
		client->overtime_end_us =
			after(now_us, client->settings.whole_reply_ms, WHOLE_REPLY_MS);
	}
	return now_us < client->overtime_end_us;
}

static enum omb_result step_receiving(struct omb_client *client, uint64_t now_us)
{
	struct omb_tcp_frame frame;
	enum omb_result result = receive_frame(client, now_us, &frame);

	if (result != OMB_OK) {
		return fail_and_close(client, result);
	}
	if (omb_tcp_reply_matches(&frame, client->transaction)) {
		bool valid;

		result = take_reply(client, &frame);
		valid = result == OMB_OK || is_exception(result);
		trace_received(client, valid ? OMB_OK : result, &frame);
		return valid ? finish(client, result) : fail(client, result);
	}
	if (frame.pdu != NULL) {
		trace_received(client, OMB_ERROR_TIMEOUT, &frame);
		if (now_us >= client->reply_deadline_us && may_look_once_more(client, now_us)) {
			client->deadline_us = AT_ONCE;
			return OMB_PENDING;
		}
	}
	client->deadline_us =
		client->in_message ? message_deadline(client) : client->reply_deadline_us;
	if (now_us < client->deadline_us) {
		return OMB_PENDING;
	}
	/* After a part of a reply, nobody knows when the rest comes. Without one, the transaction
	 * identifier tells a late reply apart, so the connection is still good (MTG 4.4.1.3). A
	 * chosen identifier does not: the automatic ones may meet it again. */
	return client->in_message || client->chosen ? fail_and_close(client, OMB_ERROR_TIMEOUT)
						    : fail(client, OMB_ERROR_TIMEOUT);
}

enum omb_result omb_client_step(struct omb_client *client)
{
	static const unsigned int events[] = {
		[CONNECTING] = OMB_WANT_SEND,
		[CLEARING] = OMB_WANT_RECEIVE | OMB_WANT_SEND,
		[SENDING] = OMB_WANT_SEND,
		[RECEIVING] = OMB_WANT_RECEIVE,
	};
	const struct omb_transport *transport = client->transport;
	enum omb_result result;
	uint64_t now_us;
	int phase;

	if (client->phase == IDLE) {
		return OMB_ERROR_ARGUMENT;
	}
	now_us = transport->ops->now_us(transport->context);
	do {
		phase = client->phase;
		if (phase == CONNECTING) {
			result = step_connecting(client, now_us);
		} else if (phase == CLEARING) {
			result = step_clearing(client, now_us);
		} else if (phase == SENDING) {
			result = step_sending(client, now_us);
		} else {
			result = step_receiving(client, now_us);
		}
	} while (result == OMB_PENDING && client->phase > phase);
	transport->ops->want(transport->context, CHANNEL,
			     result == OMB_PENDING ? events[client->phase] : 0U);
	return result;
}

uint64_t omb_client_deadline(const struct omb_client *client)
{
	return client->phase == IDLE ? OMB_NEVER : client->deadline_us;
}

/* The blocking form. */
static enum omb_result run(struct omb_client *client, const struct omb_request *request)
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

enum omb_result omb_read_coils(struct omb_client *client, uint8_t unit, uint16_t address,
			       uint16_t quantity, uint8_t *bits)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_COILS,
					    .address = address,
					    .quantity = quantity,
					    .bits = bits};

	return run(client, &request);
}

enum omb_result omb_read_discrete_inputs(struct omb_client *client, uint8_t unit, uint16_t address,
					 uint16_t quantity, uint8_t *bits)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_DISCRETE_INPUTS,
					    .address = address,
					    .quantity = quantity,
					    .bits = bits};

	return run(client, &request);
}

enum omb_result omb_read_holding_registers(struct omb_client *client, uint8_t unit,
					   uint16_t address, uint16_t quantity, uint16_t *registers)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_HOLDING_REGISTERS,
					    .address = address,
					    .quantity = quantity,
					    .registers = registers};

	return run(client, &request);
}

enum omb_result omb_read_input_registers(struct omb_client *client, uint8_t unit, uint16_t address,
					 uint16_t quantity, uint16_t *registers)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_INPUT_REGISTERS,
					    .address = address,
					    .quantity = quantity,
					    .registers = registers};

	return run(client, &request);
}

enum omb_result omb_write_coil(struct omb_client *client, uint8_t unit, uint16_t address, bool on)
{
	const uint8_t bit = on ? 1U : 0U;
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_SINGLE_COIL,
					    .address = address,
					    .write_bits = &bit};

	return run(client, &request);
}

enum omb_result omb_write_register(struct omb_client *client, uint8_t unit, uint16_t address,
				   uint16_t value)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_SINGLE_REGISTER,
					    .address = address,
					    .write_registers = &value};

	return run(client, &request);
}

enum omb_result omb_write_coils(struct omb_client *client, uint8_t unit, uint16_t address,
				uint16_t quantity, const uint8_t *bits)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_MULTIPLE_COILS,
					    .address = address,
					    .quantity = quantity,
					    .write_bits = bits};

	return run(client, &request);
}

enum omb_result omb_write_registers(struct omb_client *client, uint8_t unit, uint16_t address,
				    uint16_t quantity, const uint16_t *registers)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_WRITE_MULTIPLE_REGISTERS,
					    .address = address,
					    .quantity = quantity,
					    .write_registers = registers};

	return run(client, &request);
}

enum omb_result omb_report_server_id(struct omb_client *client, uint8_t unit, uint8_t *data,
				     size_t size, size_t *length)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_REPORT_SERVER_ID,
					    .reply = data,
					    .reply_size = size,
					    .reply_length = length};

	return run(client, &request);
}

enum omb_result omb_mask_write_register(struct omb_client *client, uint8_t unit, uint16_t address,
					uint16_t and_mask, uint16_t or_mask)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_MASK_WRITE_REGISTER,
					    .address = address,
					    .and_mask = and_mask,
					    .or_mask = or_mask};

	return run(client, &request);
}

enum omb_result omb_write_read_registers(struct omb_client *client, uint8_t unit,
					 uint16_t write_address, uint16_t write_quantity,
					 const uint16_t *write_registers, uint16_t read_address,
					 uint16_t read_quantity, uint16_t *registers)
{
	const struct omb_request request = {.unit = unit,
					    .function = OMB_READ_WRITE_REGISTERS,
					    .address = read_address,
					    .quantity = read_quantity,
					    .write_address = write_address,
					    .write_quantity = write_quantity,
					    .write_registers = write_registers,
					    .registers = registers};

	return run(client, &request);
}

enum omb_result omb_raw_request(struct omb_client *client, uint8_t unit, const uint8_t *request,
				size_t request_length, uint8_t *reply, size_t reply_size,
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
