/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: what client.c and client_line.c share. client.c has the phases of a request, on TCP and in
 * general; client_line.c has what is different on a serial line. All state is in struct omb_client.
 */
#ifndef CLIENT_LINE_H_
#define CLIENT_LINE_H_

#include "times.h"
#include <omnimodbus/client.h>

#define CHANNEL 0U

#define REPLY_MS           1000U
/* How many frames one step skips while it looks for the reply to the open request. */
#define SKIPPED_FRAMES_MAX 16U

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

static inline bool is_broadcast(const struct omb_client *client)
{
	return client->transport->framing == OMB_FRAMING_RTU &&
	       client->frame[0] == OMB_RTU_BROADCAST;
}

static inline bool is_exception(enum omb_result result)
{
	return (unsigned int)result >= 1U && (unsigned int)result <= UINT8_MAX;
}

/* How long the request takes on a serial line. */
static inline uint64_t time_on_line(const struct omb_client *client)
{
	return (uint64_t)client->frame_length * client->transport->character_us;
}

/* Forgets what came of a message. */
static inline void end_message(struct omb_client *client)
{
	client->input = (union omb_client_input){.decoder = {.length = 0U}};
	client->line_length = 0U;
	client->in_message = false;
}

static inline enum omb_result finish(struct omb_client *client, enum omb_result result)
{
	client->phase = IDLE;
	return result;
}

/* In client.c */

void omb_client_trace(const struct omb_client *client, bool sent, enum omb_result result,
		      const uint8_t *data, size_t length);

/* What came of a message so far. */
void omb_client_trace_message(const struct omb_client *client, enum omb_result result);

/* Checks the reply and hands out its data. */
enum omb_result omb_client_take_reply(struct omb_client *client, const uint8_t *pdu,
				      size_t pdu_length);

/* The request failed. Starts it again if the settings allow it, else ends it. */
enum omb_result omb_client_fail(struct omb_client *client, enum omb_result result);

/* Fails the request and closes the connection, which is of no use any more. */
enum omb_result omb_client_fail_and_close(struct omb_client *client, enum omb_result result);

/* In client_line.c, for a serial line only. The two steps go on with one phase, as those in client.c. */

enum omb_result omb_client_line_step_clearing(struct omb_client *client, uint64_t now_us);

enum omb_result omb_client_line_step_receiving(struct omb_client *client, uint64_t now_us);

/* In DRAINING: takes the echo, and tells whether the request has left. */
enum omb_result omb_client_line_has_left(struct omb_client *client, bool *left);

/* In DRAINING: whether nothing more of an echo is wanted, because it is complete or wrong. */
bool omb_client_line_echo_is_over(const struct omb_client *client);

#endif /* CLIENT_LINE_H_ */
