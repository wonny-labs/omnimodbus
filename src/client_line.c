/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The client as the master of a serial line: the phases that differ from those on TCP. client.c opens
 * and steps the client, and has the phases that both share.
 */
#include "client_line.h"

#include <string.h>

/* How often one step receives bytes that came too early; together more than the longest frame. */
#define EARLY_ROUNDS 64U

/* Drops bytes that belong to no request. More of the same may still be on its way. */
static void drop_from_line(struct omb_client *client, const struct omb_received *received,
			   enum omb_result reason)
{
	if (received->count > 0U || received->damaged) {
		omb_client_trace(client, false, reason, client->input.line, received->count);
		client->last_byte_us = received->last_byte_us;
		client->unsettled = true;
	}
}

/* The same as step_clearing() for a serial line, which must also be silent before a request (MSL
 * 2.5.1.1). */
enum omb_result omb_client_line_step_clearing(struct omb_client *client, uint64_t now_us)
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
		return omb_client_fail_and_close(client, result);
	}
	drop_from_line(client, &received, OMB_ERROR_TIMEOUT);
	if (now_us >= client->limit_us) {
		return omb_client_fail(client, OMB_ERROR_TIMEOUT);
	}
	free_us = client->last_byte_us +
		  (client->unsettled ? transport->piece_gap_us : transport->silence_us);
	free_us = later(free_us, client->quiet_until_us);
	if (now_us >= free_us && received.count == 0U && !received.damaged) {
		client->unsettled = false;
		client->phase = SENDING;
		/* A driver with small buffers takes the last bytes only when the others have left. */
		client->deadline_us =
			after(now_us, client->settings.reply_ms, REPLY_MS) + time_on_line(client);
		return OMB_PENDING;
	}
	client->deadline_us = free_us < client->limit_us ? free_us : client->limit_us;
	return OMB_PENDING;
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

bool omb_client_line_echo_is_over(const struct omb_client *client)
{
	return client->echo_open && (client->echo_wrong || missing_on_line(client) == 0U);
}

/* On a line without an echo, what came before the request has left is no reply, so it is dropped. The
 * order matters: bytes that were read before sent() was false came too early,
 * but when it is true, they can be the start of the reply, and stay. After many bytes, the next step
 * goes on, and it comes at once, because received bytes end the wait. */
enum omb_result omb_client_line_has_left(struct omb_client *client, bool *left)
{
	const struct omb_transport *transport = client->transport;
	struct omb_received received = {0};
	unsigned int rounds = 0U;
	enum omb_result result = take_echo(client);

	if (result != OMB_OK) {
		return result;
	}
	do {
		if (!transport->local_echo) {
			result = transport->ops->receive(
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

/* The request fails because of what came on the serial line. RTU has no transaction identifier, so
 * nothing may be sent while the right reply can still come (MSL 2.4.1). */
static enum omb_result fail_on_line(struct omb_client *client, enum omb_result result)
{
	omb_client_trace_message(client, result);
	end_message(client);
	client->quiet_until_us = client->reply_deadline_us;
	client->unsettled = true;
	return omb_client_fail(client, result);
}

/* A frame has ended. OMB_ERROR_UNIT_MISMATCH: it is from another unit and is dropped, and the
 * wait goes on (MSL 2.4.1). */
static enum omb_result take_from_line(struct omb_client *client)
{
	const uint8_t *pdu;
	size_t pdu_length;
	enum omb_result result = omb_rtu_reply_check(client->input.line, client->line_length,
						     client->frame[0], &pdu, &pdu_length);

	if (result == OMB_ERROR_UNIT_MISMATCH) {
		omb_client_trace_message(client, result);
		end_message(client);
		client->other_unit = true;
		client->unsettled = true;
		return result;
	}
	if (result == OMB_OK) {
		result = omb_client_take_reply(client, pdu, pdu_length);
	}
	if (result != OMB_OK && !is_exception(result)) {
		return fail_on_line(client, result);
	}
	omb_client_trace_message(client, OMB_OK);
	end_message(client);
	client->unsettled = false;
	return finish(client, result);
}

/* The wait after a broadcast. No slave replies, so every byte is dropped. */
static enum omb_result step_after_broadcast(struct omb_client *client, uint64_t now_us)
{
	const struct omb_transport *transport = client->transport;
	struct omb_received received = {0};
	enum omb_result result =
		transport->ops->receive(transport->context, CHANNEL, client->input.line,
					sizeof(client->input.line), &received);

	if (result != OMB_OK) {
		return omb_client_fail_and_close(client, result);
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
enum omb_result omb_client_line_step_receiving(struct omb_client *client, uint64_t now_us)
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
			return omb_client_fail_and_close(client, result);
		}
		if (missing > 0U &&
		    (!client->in_message ||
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
	return omb_client_fail(client,
			       client->other_unit ? OMB_ERROR_UNIT_MISMATCH : OMB_ERROR_TIMEOUT);
}
