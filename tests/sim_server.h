/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A transport without a network and without real time, for a TCP server with many clients. It uses
 * the public headers only, as the transport of a user would. A test sets which peers come, what
 * they send and when; the clock moves only in wait().
 */
#ifndef SIM_SERVER_H_
#define SIM_SERVER_H_

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <omnimodbus/tcp_frame.h>
#include <omnimodbus/transport.h>

#define SIM_PEERS      12U
#define SIM_CHANNELS   8U
#define SIM_PEER_BYTES 4096U
#define SIM_WAITS_MAX  100000U

enum sim_state {
	SIM_COMING, /* until the server takes it, or for ever if arrives_us is OMNIMODBUS_NEVER */
	SIM_TAKEN,  /* accept() returned it */
	SIM_CONNECTED,
	SIM_REJECTED,
	SIM_CLOSED, /* by the server */
};

struct sim_peer {
	struct omnimodbus_address address;
	uint64_t arrives_us;
	enum sim_state state;
	size_t channel;
	uint64_t ended_us; /* when the server rejected or closed it */

	/* What the peer sends, each byte with its time. */
	uint8_t bytes[SIM_PEER_BYTES];
	uint64_t times[SIM_PEER_BYTES];
	size_t count;
	size_t taken;
	uint64_t closed_us;                   /* the peer closes; OMNIMODBUS_NEVER if it does not */
	enum omnimodbus_result receive_error; /* if not OMNIMODBUS_OK */
	size_t receive_max;            /* bytes for each call */

	/* What the peer received. */
	uint8_t received[SIM_PEER_BYTES];
	size_t received_count;
	uint64_t received_us;  /* the last byte */
	size_t send_max;       /* bytes for each call */
	uint64_t send_free_us; /* takes nothing before this time */
	enum omnimodbus_result send_error;
};

struct sim_server {
	struct omnimodbus_transport transport;
	uint64_t now_us;
	struct sim_peer peers[SIM_PEERS];
	int on_channel[SIM_CHANNELS]; /* the index of the peer, or -1 */
	unsigned int events[SIM_CHANNELS];
	unsigned int listener_events;
	enum omnimodbus_result open_result;
	bool listening;
	int taken; /* the peer between accept() and assign() or reject(), or -1 */
	enum omnimodbus_result accept_error; /* if not OMNIMODBUS_OK */
	unsigned int accepts;         /* calls */
	unsigned int waits;
};

static void sim_server_fail(const char *what)
{
	printf("  sim: %s\n", what);
	exit(2);
}

static uint64_t sim_server_now(void *context)
{
	return ((struct sim_server *)context)->now_us;
}

static enum omnimodbus_result sim_server_open(void *context)
{
	struct sim_server *sim = context;

	if (sim->listening) {
		sim_server_fail("open() while it listens");
	}
	sim->listening = sim->open_result == OMNIMODBUS_OK;
	return sim->open_result;
}

/* The peer that waits longest, or -1. */
static int sim_server_next(const struct sim_server *sim)
{
	int next = -1;

	for (int i = 0; i < (int)SIM_PEERS; i++) {
		if (sim->peers[i].state == SIM_COMING &&
		    sim->peers[i].arrives_us != OMNIMODBUS_NEVER &&
		    (next < 0 || sim->peers[i].arrives_us < sim->peers[next].arrives_us)) {
			next = i;
		}
	}
	return next;
}

static enum omnimodbus_result sim_server_accept(void *context, struct omnimodbus_address *peer)
{
	struct sim_server *sim = context;
	int next = sim_server_next(sim);

	if (!sim->listening || sim->taken >= 0) {
		sim_server_fail("wrong call of accept()");
	}
	sim->accepts++;
	if (next < 0 || sim->peers[next].arrives_us > sim->now_us) {
		return OMNIMODBUS_PENDING;
	}
	if (sim->accept_error != OMNIMODBUS_OK) {
		return sim->accept_error;
	}
	sim->taken = next;
	sim->peers[next].state = SIM_TAKEN;
	*peer = sim->peers[next].address;
	return OMNIMODBUS_OK;
}

static void sim_server_assign(void *context, size_t channel)
{
	struct sim_server *sim = context;

	if (sim->taken < 0 || channel >= sim->transport.channel_count ||
	    sim->on_channel[channel] >= 0) {
		sim_server_fail("wrong call of assign()");
	}
	sim->on_channel[channel] = sim->taken;
	sim->events[channel] = 0U;
	sim->peers[sim->taken].channel = channel;
	sim->peers[sim->taken].state = SIM_CONNECTED;
	sim->taken = -1;
}

static void sim_server_reject(void *context)
{
	struct sim_server *sim = context;

	if (sim->taken < 0) {
		sim_server_fail("wrong call of reject()");
	}
	sim->peers[sim->taken].state = SIM_REJECTED;
	sim->peers[sim->taken].ended_us = sim->now_us;
	sim->taken = -1;
}

static struct sim_peer *sim_server_peer(struct sim_server *sim, size_t channel)
{
	if (channel >= sim->transport.channel_count || sim->on_channel[channel] < 0) {
		sim_server_fail("call for a closed channel");
	}
	return &sim->peers[sim->on_channel[channel]];
}

static enum omnimodbus_result sim_server_receive(void *context, size_t channel, uint8_t *data,
						 size_t size, struct omnimodbus_received *received)
{
	struct sim_server *sim = context;
	struct sim_peer *peer = sim_server_peer(sim, channel);

	if (size == 0U) {
		sim_server_fail("receive() without space");
	}
	*received = (struct omnimodbus_received){.last_byte_us = sim->now_us};
	if (peer->receive_error != OMNIMODBUS_OK) {
		return peer->receive_error;
	}
	while (received->count < size && received->count < peer->receive_max &&
	       peer->taken < peer->count && peer->times[peer->taken] <= sim->now_us) {
		data[received->count++] = peer->bytes[peer->taken++];
	}
	if (received->count == 0U && peer->closed_us <= sim->now_us) {
		return OMNIMODBUS_ERROR_CLOSED;
	}
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result sim_server_send(void *context, size_t channel, const uint8_t *data,
					      size_t length, size_t *count)
{
	struct sim_server *sim = context;
	struct sim_peer *peer = sim_server_peer(sim, channel);
	const size_t space = SIM_PEER_BYTES - peer->received_count;

	if (length == 0U) {
		sim_server_fail("wrong call of send()");
	}
	*count = 0U;
	if (peer->send_error != OMNIMODBUS_OK) {
		return peer->send_error;
	}
	if (space == 0U) {
		peer->send_free_us = OMNIMODBUS_NEVER; /* a client that does not read any more */
	}
	if (sim->now_us < peer->send_free_us) {
		return OMNIMODBUS_OK;
	}
	*count = length < peer->send_max ? length : peer->send_max;
	*count = *count < space ? *count : space;
	memcpy(&peer->received[peer->received_count], data, *count);
	peer->received_count += *count;
	peer->received_us = sim->now_us;
	return OMNIMODBUS_OK;
}

static bool sim_server_sent(void *context, size_t channel)
{
	(void)context;
	(void)channel;
	return true;
}

static void sim_server_want(void *context, size_t channel, unsigned int events)
{
	struct sim_server *sim = context;

	if (channel == OMNIMODBUS_LISTENER) {
		sim->listener_events = events;
	} else if (channel < sim->transport.channel_count) {
		sim->events[channel] = events;
	} else {
		sim_server_fail("wrong channel for want()");
	}
}

static uint64_t sim_earlier(uint64_t a, uint64_t b)
{
	return a < b ? a : b;
}

/* When the next wanted event comes. */
static uint64_t sim_server_next_event(const struct sim_server *sim)
{
	int next = sim_server_next(sim);
	uint64_t time_us = OMNIMODBUS_NEVER;

	if (sim->listening && sim->listener_events != 0U && next >= 0) {
		time_us = sim->peers[next].arrives_us;
	}
	for (size_t i = 0U; i < sim->transport.channel_count; i++) {
		const struct sim_peer *peer;

		if (sim->on_channel[i] < 0) {
			continue;
		}
		peer = &sim->peers[sim->on_channel[i]];
		if ((sim->events[i] & OMNIMODBUS_WANT_RECEIVE) != 0U) {
			if (peer->taken < peer->count) {
				time_us = sim_earlier(time_us, peer->times[peer->taken]);
			}
			time_us = sim_earlier(time_us, peer->closed_us);
		}
		if ((sim->events[i] & OMNIMODBUS_WANT_SEND) != 0U) {
			time_us = sim_earlier(time_us, peer->send_free_us);
		}
	}
	return time_us;
}

static void sim_server_wait(void *context, uint64_t until_us)
{
	struct sim_server *sim = context;
	uint64_t next = sim_earlier(until_us, sim_server_next_event(sim));

	if (next == OMNIMODBUS_NEVER || ++sim->waits > SIM_WAITS_MAX) {
		sim_server_fail("this wait would never end");
	}
	if (next > sim->now_us) {
		sim->now_us = next;
	}
}

static void sim_server_close(void *context, size_t channel)
{
	struct sim_server *sim = context;

	if (channel == OMNIMODBUS_LISTENER) {
		sim->listening = false;
		sim->listener_events = 0U;
		return;
	}
	if (channel >= sim->transport.channel_count) {
		sim_server_fail("wrong channel for close()");
	}
	sim->events[channel] = 0U;
	if (sim->on_channel[channel] >= 0) {
		struct sim_peer *peer = &sim->peers[sim->on_channel[channel]];

		peer->state = SIM_CLOSED;
		peer->ended_us = sim->now_us;
		sim->on_channel[channel] = -1;
	}
}

static const struct omnimodbus_transport_ops sim_server_ops = {
	.now_us = sim_server_now,
	.open = sim_server_open,
	.accept = sim_server_accept,
	.assign = sim_server_assign,
	.reject = sim_server_reject,
	.receive = sim_server_receive,
	.send = sim_server_send,
	.sent = sim_server_sent,
	.want = sim_server_want,
	.wait = sim_server_wait,
	.close = sim_server_close,
};

static void sim_server_init(struct sim_server *sim, size_t channel_count)
{
	memset(sim, 0, sizeof(*sim));
	sim->transport.ops = &sim_server_ops;
	sim->transport.context = sim;
	sim->transport.framing = OMNIMODBUS_FRAMING_TCP;
	sim->transport.channel_count = channel_count;
	sim->now_us = 1000000U;
	sim->taken = -1;
	for (size_t i = 0U; i < SIM_CHANNELS; i++) {
		sim->on_channel[i] = -1;
	}
	for (size_t i = 0U; i < SIM_PEERS; i++) {
		struct sim_peer *peer = &sim->peers[i];

		peer->address = (struct omnimodbus_address){
			4U, {192, 0, 2, (uint8_t)(i + 1U)}, (uint16_t)(50000U + i), 0U};
		peer->arrives_us = OMNIMODBUS_NEVER;
		peer->closed_us = OMNIMODBUS_NEVER;
		peer->receive_max = SIM_PEER_BYTES;
		peer->send_max = SIM_PEER_BYTES;
	}
}

/* The peer sends these bytes, the first after delay_us and each later one after gap_us more. */
static void sim_peer_sends(struct sim_server *sim, struct sim_peer *peer, const uint8_t *data,
			   size_t length, uint64_t delay_us, uint64_t gap_us)
{
	if (length > SIM_PEER_BYTES - peer->count) {
		sim_server_fail("too many bytes");
	}
	for (size_t i = 0U; i < length; i++) {
		peer->bytes[peer->count] = data[i];
		peer->times[peer->count] = sim->now_us + delay_us + i * gap_us;
		peer->count++;
	}
}

#endif /* SIM_SERVER_H_ */
