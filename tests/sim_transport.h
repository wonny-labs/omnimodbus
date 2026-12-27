/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A transport without a network and without real time, for one TCP connection of a client or for one
 * serial line of a master or slave. The peer is the other side. It uses the public headers only, as
 * the transport of a user would. A test sets what happens and when; the clock moves only in wait().
 */
#ifndef SIM_TRANSPORT_H_
#define SIM_TRANSPORT_H_

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <omnimodbus/tcp_frame.h>
#include <omnimodbus/transport.h>

#define SIM_BYTES     8192U
#define SIM_SCRIPT    8U
#define SIM_WAITS_MAX 100000U

struct sim_open {
	enum omnimodbus_result result;
	uint64_t delay_us; /* OMNIMODBUS_NEVER: the peer does not answer */
};

struct sim {
	struct omnimodbus_transport transport;
	uint64_t now_us;

	/* The attempts to open, in order. Each one after the script succeeds at once. */
	struct sim_open script[SIM_SCRIPT];
	unsigned int opens;
	unsigned int closes;
	bool opening;
	bool connected;
	uint64_t open_done_us;

	/* What the peer sends, each byte with its time. */
	uint8_t bytes[SIM_BYTES];
	uint64_t times[SIM_BYTES];
	bool damaged[SIM_BYTES]; /* a character with a parity error: it is reported, not given out */
	bool own[SIM_BYTES];     /* the echo of a sent byte */
	size_t count;
	size_t taken;
	uint64_t received_us;          /* when the client last got a byte */
	uint64_t closed_us;            /* the peer closes; OMNIMODBUS_NEVER if it does not */
	enum omnimodbus_result receive_error; /* for the next receive(), if not OMNIMODBUS_OK */
	size_t receive_max;            /* bytes for each call */
	size_t holds;                  /* bytes that can wait for receive(); 0: any number. What comes
	                                * after that is lost, and damaged is set */

	/* What the peer received. */
	uint8_t sent[SIM_BYTES];
	size_t sent_count;
	size_t frame_start; /* in sent */
	unsigned int frames;
	size_t send_max;       /* bytes for each call */
	uint64_t send_free_us; /* takes nothing before this time */
	enum omnimodbus_result send_error;
	uint64_t line_free_us; /* serial line: the end of the last stop bit; OMNIMODBUS_NEVER if it
	                        * is stuck */
	bool small_buffer;     /* serial line: takes the next bytes only when the others have left */
	uint64_t sent_late_us; /* serial line: sent() is true only this much later */
	bool echoes;           /* serial line: the line returns the sent bytes */
	uint64_t frame_us;     /* when the last whole frame was taken */
	/* Called for each whole request frame. */
	void (*on_request)(struct sim *sim, const uint8_t *frame, size_t length);

	unsigned int events;
	unsigned int waits;
};

/* The peer sends these bytes, the first after delay_us and each later one after gap_us more. But no
 * byte comes before one that is still ahead of it. */
static void sim_peer_sends(struct sim *sim, const uint8_t *data, size_t length, uint64_t delay_us,
			   uint64_t gap_us)
{
	if (length > SIM_BYTES - sim->count) {
		printf("  sim: too many bytes\n");
		exit(2);
	}
	for (size_t i = 0U; i < length; i++) {
		sim->bytes[sim->count] = data[i];
		sim->times[sim->count] = sim->now_us + delay_us + i * gap_us;
		if (sim->count > sim->taken && sim->times[sim->count] < sim->times[sim->count - 1U]) {
			sim->times[sim->count] = sim->times[sim->count - 1U];
		}
		sim->count++;
	}
}

static uint64_t sim_now(void *context)
{
	return ((struct sim *)context)->now_us;
}

static enum omnimodbus_result sim_open(void *context)
{
	struct sim *sim = context;
	struct sim_open attempt = {OMNIMODBUS_OK, 0U};
	unsigned int number = sim->opening ? sim->opens - 1U : sim->opens;

	if (sim->connected) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	if (number < SIM_SCRIPT) {
		attempt = sim->script[number];
	}
	if (!sim->opening) {
		sim->opens++;
		sim->opening = true;
		sim->open_done_us = attempt.delay_us == OMNIMODBUS_NEVER
					    ? OMNIMODBUS_NEVER
					    : sim->now_us + attempt.delay_us;
	}
	if (sim->now_us < sim->open_done_us) {
		return OMNIMODBUS_PENDING;
	}
	sim->opening = false;
	sim->connected = attempt.result == OMNIMODBUS_OK;
	return attempt.result;
}

static enum omnimodbus_result sim_receive(void *context, size_t channel, uint8_t *data, size_t size,
					  struct omnimodbus_received *received)
{
	struct sim *sim = context;

	if (channel != 0U || !sim->connected || size == 0U) {
		printf("  sim: wrong call of receive()\n");
		exit(2);
	}
	*received = (struct omnimodbus_received){.last_byte_us = sim->now_us};
	if (sim->receive_error != OMNIMODBUS_OK) {
		return sim->receive_error;
	}
	if (sim->holds != 0U && sim->count - sim->taken > sim->holds &&
	    sim->times[sim->taken + sim->holds] <= sim->now_us) {
		sim->damaged[sim->taken + sim->holds] = true;
	}
	while (received->count < size && received->count < sim->receive_max &&
	       sim->taken < sim->count && sim->times[sim->taken] <= sim->now_us) {
		if (sim->damaged[sim->taken]) {
			received->damaged = true;
			sim->taken++;
			break;
		}
		data[received->count++] = sim->bytes[sim->taken++];
	}
	if (received->count > 0U || received->damaged) {
		sim->received_us = sim->now_us;
		if (sim->transport.knows_arrival) {
			received->last_byte_us = sim->times[sim->taken - 1U];
		}
	}
	if (received->count == 0U && !received->damaged && sim->closed_us <= sim->now_us) {
		return OMNIMODBUS_ERROR_CLOSED;
	}
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result sim_send(void *context, size_t channel, const uint8_t *data,
				       size_t length, size_t *count)
{
	struct sim *sim = context;

	if (channel != 0U || !sim->connected || length == 0U ||
	    length > SIM_BYTES - sim->sent_count) {
		printf("  sim: wrong call of send()\n");
		exit(2);
	}
	*count = 0U;
	if (sim->send_error != OMNIMODBUS_OK) {
		return sim->send_error;
	}
	if (sim->now_us < sim->send_free_us) {
		return OMNIMODBUS_OK;
	}
	*count = length < sim->send_max ? length : sim->send_max;
	memcpy(&sim->sent[sim->sent_count], data, *count);
	sim->sent_count += *count;
	for (size_t i = 0U; sim->transport.framing == OMNIMODBUS_FRAMING_RTU && i < *count; i++) {
		if (sim->line_free_us != OMNIMODBUS_NEVER) {
			sim->line_free_us = sim->transport.character_us +
					    (sim->line_free_us > sim->now_us ? sim->line_free_us
									     : sim->now_us);
		}
		if (sim->echoes) {
			sim_peer_sends(sim, &data[i], 1U, sim->line_free_us - sim->now_us, 0U);
			sim->own[sim->count - 1U] = true;
		}
	}
	if (sim->small_buffer) {
		sim->send_free_us = sim->line_free_us;
	}
	if (*count == length) {
		sim->frames++;
		sim->frame_us = sim->now_us;
		if (sim->on_request != NULL) {
			sim->on_request(sim, &sim->sent[sim->frame_start],
					sim->sent_count - sim->frame_start);
		}
		sim->frame_start = sim->sent_count;
	}
	return OMNIMODBUS_OK;
}

static bool sim_sent(void *context, size_t channel)
{
	const struct sim *sim = context;

	(void)channel;
	return sim->line_free_us != OMNIMODBUS_NEVER &&
	       sim->now_us >= sim->line_free_us + sim->sent_late_us;
}

static void sim_want(void *context, size_t channel, unsigned int events)
{
	(void)channel;
	((struct sim *)context)->events = events;
}

/* When the next wanted event comes, or until_us if that is earlier. */
static uint64_t sim_next_event(const struct sim *sim, uint64_t until_us)
{
	uint64_t next = until_us;

	if (sim->opening && sim->events != 0U && sim->open_done_us < next) {
		next = sim->open_done_us;
	}
	if (sim->connected && (sim->events & OMNIMODBUS_WANT_RECEIVE) != 0U) {
		if (sim->taken < sim->count && sim->times[sim->taken] < next) {
			next = sim->times[sim->taken];
		}
		if (sim->closed_us < next) {
			next = sim->closed_us;
		}
	}
	if (sim->connected && (sim->events & OMNIMODBUS_WANT_SEND) != 0U &&
	    sim->send_free_us < next) {
		next = sim->send_free_us;
	}
	return next;
}

static void sim_wait(void *context, uint64_t until_us)
{
	struct sim *sim = context;
	uint64_t next = sim_next_event(sim, until_us);

	if (next == OMNIMODBUS_NEVER || ++sim->waits > SIM_WAITS_MAX) {
		printf("  sim: this wait would never end\n");
		exit(2);
	}
	if (next > sim->now_us) {
		sim->now_us = next;
	}
}

static void sim_close(void *context, size_t channel)
{
	struct sim *sim = context;

	(void)channel;
	sim->closes++;
	sim->connected = false;
	sim->opening = false;
	sim->taken = sim->count;
	sim->line_free_us = 0U;
	sim->frame_start = sim->sent_count;
	sim->closed_us = OMNIMODBUS_NEVER;
	sim->receive_error = OMNIMODBUS_OK;
	sim->send_error = OMNIMODBUS_OK;
	sim->events = 0U;
}

static const struct omnimodbus_transport_ops sim_ops = {
	.now_us = sim_now,
	.open = sim_open,
	.receive = sim_receive,
	.send = sim_send,
	.sent = sim_sent,
	.want = sim_want,
	.wait = sim_wait,
	.close = sim_close,
};

static void sim_init(struct sim *sim)
{
	memset(sim, 0, sizeof(*sim));
	sim->transport.ops = &sim_ops;
	sim->transport.context = sim;
	sim->transport.framing = OMNIMODBUS_FRAMING_TCP;
	sim->now_us = 1000000U;
	sim->closed_us = OMNIMODBUS_NEVER;
	sim->receive_max = SIM_BYTES;
	sim->send_max = SIM_BYTES;
}

/* A serial line with 9600 baud and 11 bits for each character. */
static inline void sim_init_line(struct sim *sim)
{
	sim_init(sim);
	sim->transport.framing = OMNIMODBUS_FRAMING_RTU;
	sim->transport.channel_count = 1U;
	sim->transport.character_us = 1146U;
	sim->transport.silence_us = 4011U;
	sim->transport.piece_gap_us = 20000U;
}

#endif /* SIM_TRANSPORT_H_ */
