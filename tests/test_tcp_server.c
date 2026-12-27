/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server on a simulated TCP transport with up to 8 clients: requests, time limits, new clients
 * and faults. The clock is simulated, so each time is exact.
 */
#include "check.h"
#include "sim_server.h"
#include <omnimodbus/server.h>

#define MS          1000U
#define REGISTERS   200U
#define REQUEST_LEN 12U /* reads one register */
#define REPLY_LEN   11U

static struct sim_server sim;
static struct omb_server server;
static struct omb_server_connection connections[SIM_CHANNELS];
static uint16_t registers[REGISTERS];
static struct omb_tables tables;

/* Opens a server for connection_count clients on a fresh simulation. The settings need no data and
 * no connections. */
static void begin(size_t connection_count, const struct omb_server_settings *settings)
{
	struct omb_server_settings all = {0};

	sim_server_init(&sim, SIM_CHANNELS);
	for (uint16_t i = 0U; i < REGISTERS; i++) {
		registers[i] = (uint16_t)(0x5500U + i);
	}
	tables = (struct omb_tables){.holding_registers = {registers, 0U, REGISTERS}};
	if (settings != NULL) {
		all = *settings;
	}
	if (all.callbacks == NULL) {
		all.callbacks = &omb_table_callbacks;
		all.context = &tables;
	}
	all.connections = connections;
	all.connection_count = connection_count;
	server = (struct omb_server){0};
	CHECK_INT(omb_server_open(&server, &sim.transport, &all), OMB_OK);
}

/* Steps and waits until a time, and until nothing is left to do at that time. */
static void run_until(uint64_t time_us)
{
	for (unsigned int steps = 0U; steps < SIM_WAITS_MAX; steps++) {
		uint64_t next;

		CHECK_INT(omb_server_step(&server), OMB_OK);
		next = sim_earlier(omb_server_deadline(&server),
				   sim_server_next_event(&sim));
		if (next > sim.now_us && sim.now_us >= time_us) {
			return;
		}
		sim_server_wait(&sim, sim_earlier(next, time_us));
	}
	sim_server_fail("the server always has something to do");
}

static void run_for(uint64_t ms)
{
	run_until(sim.now_us + ms * MS);
}

/* A peer connects; if the server takes it, it has a channel afterwards. */
static struct sim_peer *connect_peer(unsigned int number)
{
	sim.peers[number].arrives_us = sim.now_us;
	run_for(0);
	return &sim.peers[number];
}

static void connect_peers(unsigned int count)
{
	for (unsigned int i = 0U; i < count; i++) {
		CHECK_INT(connect_peer(i)->state, SIM_CONNECTED);
	}
}

/* A request for one register, and the right reply to it. The transaction is that of the caller. */
static void make_request(uint8_t request[REQUEST_LEN], uint16_t transaction, uint8_t address)
{
	const uint8_t bytes[REQUEST_LEN] = {(uint8_t)(transaction >> 8), (uint8_t)transaction,
					    0, 0, 0, 6, 0x21, 0x03, 0, address, 0, 1};

	memcpy(request, bytes, REQUEST_LEN);
}

static void make_reply(uint8_t reply[REPLY_LEN], uint16_t transaction, uint8_t address)
{
	const uint8_t bytes[REPLY_LEN] = {(uint8_t)(transaction >> 8), (uint8_t)transaction,
					  0, 0, 0, 5, 0x21, 0x03, 2, 0x55, address};

	memcpy(reply, bytes, REPLY_LEN);
}

static void ask(struct sim_peer *peer, uint16_t transaction, uint8_t address)
{
	uint8_t request[REQUEST_LEN];

	make_request(request, transaction, address);
	sim_peer_sends(&sim, peer, request, sizeof(request), 0U, 0U);
}

/* Whether the last bytes that the peer received are the right reply. */
static bool has_reply(const struct sim_peer *peer, uint16_t transaction, uint8_t address)
{
	uint8_t reply[REPLY_LEN];

	make_reply(reply, transaction, address);
	return peer->received_count >= REPLY_LEN &&
	       memcmp(&peer->received[peer->received_count - REPLY_LEN], reply, REPLY_LEN) == 0;
}

/* Requests and replies */

static struct {
	unsigned int calls;
	struct omb_access access;
	struct omb_peer_address peer;
} seen;

static enum omb_result look_at_access(const struct omb_access *access,
				      enum omb_table table, uint16_t address,
				      uint16_t quantity, uint16_t *values)
{
	(void)table;
	(void)address;
	memset(values, 0, quantity * sizeof(*values));
	seen.calls++;
	seen.access = *access;
	if (access->peer != NULL) {
		seen.peer = *access->peer;
	}
	return OMB_OK;
}

static const struct omb_server_callbacks looking = {.read_registers = look_at_access};

static void a_request_gets_its_reply(void)
{
	struct sim_peer *peer;

	begin(2, NULL);
	peer = connect_peer(0);
	CHECK_INT(peer->state, SIM_CONNECTED);
	ask(peer, 0xBEEF, 7);
	run_for(0);
	CHECK_INT(peer->received_count, REPLY_LEN);
	CHECK(has_reply(peer, 0xBEEF, 7));
	ask(peer, 0xBEEF, 8); /* the same identifier again */
	run_for(0);
	CHECK_INT(peer->received_count, 2U * REPLY_LEN);
	CHECK(has_reply(peer, 0xBEEF, 8));
	omb_server_close(&server);
}

/* SRV-1 and MTG 4.4.1.2: the server answers every unit, and the callback sees which. */
static void the_callbacks_see_the_unit_and_the_client(void)
{
	static const uint8_t units[] = {0U, 1U, 247U, 255U};
	int context;

	begin(2, &(const struct omb_server_settings){.callbacks = &looking,
						     .context = &context});
	connect_peers(2);
	memset(&seen, 0, sizeof(seen));
	for (unsigned int i = 0U; i < sizeof(units); i++) {
		uint8_t request[REQUEST_LEN];
		struct sim_peer *peer = &sim.peers[i % 2U];

		make_request(request, 1, 0);
		request[6] = units[i];
		sim_peer_sends(&sim, peer, request, sizeof(request), 0U, 0U);
		run_for(0);
		CHECK_INT(seen.calls, i + 1U);
		CHECK_INT(seen.access.unit, units[i]);
		CHECK(seen.access.context == &context);
		CHECK(seen.access.peer != NULL);
		CHECK_INT(seen.peer.family, 4);
		CHECK_BYTES(seen.peer.bytes, peer->address.bytes, 4);
		CHECK_INT(seen.peer.port, peer->address.port);
		CHECK_INT(peer->received[peer->received_count - REPLY_LEN + 6U], units[i]);
	}
	omb_server_close(&server);
}

static void a_refused_request_gets_an_exception_and_the_connection_stays(void)
{
	static const uint8_t unknown[] = {0x12, 0x34, 0, 0, 0, 2, 0x21, 0x41};
	static const uint8_t reply[] = {0x12, 0x34, 0, 0, 0, 3, 0x21, 0xC1, 0x01};
	struct sim_peer *peer;

	begin(1, NULL);
	peer = connect_peer(0);
	sim_peer_sends(&sim, peer, unknown, sizeof(unknown), 0U, 0U);
	run_for(0);
	CHECK_INT(peer->received_count, sizeof(reply));
	CHECK_BYTES(peer->received, reply, sizeof(reply));
	ask(peer, 5, REGISTERS);
	run_for(0);
	CHECK_INT(peer->received[peer->received_count - 1U], OMB_ILLEGAL_DATA_ADDRESS);
	ask(peer, 6, 1);
	run_for(0);
	CHECK(has_reply(peer, 6, 1));
	omb_server_close(&server);
}

/* TCP-3 */
static void requests_that_arrive_together_are_answered_in_order(void)
{
	struct sim_peer *peer;
	uint8_t reply[REPLY_LEN];

	begin(1, NULL);
	peer = connect_peer(0);
	for (uint8_t i = 0U; i < 3U; i++) {
		ask(peer, (uint16_t)(100U + i), i);
	}
	for (unsigned int i = 0U; i < 3U; i++) {
		CHECK_INT(omb_server_step(&server), OMB_OK);
		CHECK_INT(peer->received_count, (i + 1U) * REPLY_LEN); /* one for each step */
		/* A program that waits now goes on at once. */
		CHECK(i == 2U || sim_server_next_event(&sim) <= sim.now_us);
	}
	for (uint8_t i = 0U; i < 3U; i++) {
		make_reply(reply, (uint16_t)(100U + i), i);
		CHECK_BYTES(&peer->received[i * REPLY_LEN], reply, REPLY_LEN);
	}
	omb_server_close(&server);
}

static void single_bytes_make_whole_messages(void)
{
	uint8_t request[REQUEST_LEN];
	struct sim_peer *peer;

	begin(1, NULL);
	peer = connect_peer(0);
	peer->send_max = 1;
	make_request(request, 0x0102, 9);
	sim_peer_sends(&sim, peer, request, sizeof(request), 0U, 10U * MS);
	run_for(100);
	CHECK_INT(peer->received_count, 0);
	run_for(30);
	CHECK_INT(peer->received_count, REPLY_LEN);
	CHECK(has_reply(peer, 0x0102, 9));

	/* The same when the bytes are there and the system gives them out one by one. */
	peer->receive_max = 1;
	ask(peer, 0x0103, 10);
	run_for(0);
	CHECK(has_reply(peer, 0x0103, 10));
	omb_server_close(&server);
}

/* TCP-2. The first client stops inside a request, or takes no reply. */
static void a_stalled_client_does_not_delay_the_others(void)
{
	for (unsigned int kind = 0U; kind < 2U; kind++) {
		uint8_t request[REQUEST_LEN];

		begin(8, NULL);
		connect_peers(8);
		make_request(request, 1, 1);
		sim_peer_sends(&sim, &sim.peers[0], request, kind == 0U ? 9U : REQUEST_LEN, 0U, 0U);
		sim.peers[0].send_free_us = OMB_NEVER;
		for (unsigned int round = 0U; round < 3U; round++) {
			uint64_t start = sim.now_us;

			for (uint8_t i = 1U; i < 8U; i++) {
				ask(&sim.peers[i], (uint16_t)(round * 8U + i), i);
			}
			run_for(1000);
			for (uint8_t i = 1U; i < 8U; i++) {
				CHECK(has_reply(&sim.peers[i], (uint16_t)(round * 8U + i), i));
				CHECK_INT(sim.peers[i].received_us, start);
			}
		}
		CHECK_INT(sim.peers[0].received_count, 0);
		CHECK_INT(sim.peers[0].state, SIM_CONNECTED);
		omb_server_close(&server);
	}
}

/* No client can hold a step: each gets one request answered, and the first place moves on. */
static void each_step_serves_every_client_once_and_begins_with_the_next(void)
{
	static const uint16_t clients = 3U;
	uint8_t order[6];
	unsigned int count = 0U;

	begin(clients, &(const struct omb_server_settings){.callbacks = &looking});
	connect_peers(clients);
	for (unsigned int i = 0U; i < 2U * clients; i++) {
		ask(&sim.peers[i % clients], 1, 0);
	}
	memset(&seen, 0, sizeof(seen));
	for (unsigned int step = 0U; step < 2U; step++) {
		CHECK_INT(omb_server_step(&server), OMB_OK);
		CHECK_INT(seen.calls, (step + 1U) * clients);
		order[count++] = seen.peer.bytes[3];
	}
	/* The last one of a step differs from step to step. */
	CHECK(order[0] != order[1]);
	omb_server_close(&server);
}

/* Time limits (API-3, SEC-2) */

static void a_request_that_stops_or_trickles_in_ends_the_connection(void)
{
	uint8_t request[REQUEST_LEN];
	struct sim_peer *peer;
	uint64_t start;

	begin(2, NULL);
	peer = connect_peer(0);
	make_request(request, 1, 1);
	start = sim.now_us;
	sim_peer_sends(&sim, peer, request, 5, 0U, 1000U * MS);
	run_for(20000);
	CHECK_INT(peer->state, SIM_CLOSED);
	CHECK_INT(peer->ended_us - start, 5000U * MS);
	CHECK_INT(peer->received_count, 0);
	omb_server_close(&server);

	begin(2, &(const struct omb_server_settings){.whole_message_ms = 70});
	peer = connect_peer(0);
	run_for(1000); /* the time begins with the first byte */
	CHECK_INT(peer->state, SIM_CONNECTED);
	start = sim.now_us;
	sim_peer_sends(&sim, peer, request, 11, 0U, 0U);
	run_for(1000);
	CHECK_INT(peer->state, SIM_CLOSED);
	CHECK_INT(peer->ended_us - start, 70U * MS);
	omb_server_close(&server);
}

static void the_gap_limit_counts_from_byte_to_byte(void)
{
	uint8_t request[REQUEST_LEN];
	struct sim_peer *peer;
	uint64_t start;

	begin(2, &(const struct omb_server_settings){.byte_gap_ms = 100});
	peer = connect_peer(0);
	make_request(request, 1, 1);
	sim_peer_sends(&sim, peer, request, sizeof(request), 0U, 90U * MS);
	run_for(1200);
	CHECK(has_reply(peer, 1, 1));
	start = sim.now_us;
	sim_peer_sends(&sim, peer, request, 3, 0U, 90U * MS);
	run_for(1000);
	CHECK_INT(peer->state, SIM_CLOSED);
	CHECK_INT(peer->ended_us - start, 280U * MS);
	omb_server_close(&server);
}

static void a_client_that_takes_no_reply_loses_its_connection(void)
{
	struct sim_peer *peer;
	uint64_t start;

	begin(2, NULL);
	peer = connect_peer(0);
	peer->send_free_us = OMB_NEVER;
	start = sim.now_us;
	ask(peer, 1, 1);
	run_for(20000);
	CHECK_INT(peer->state, SIM_CLOSED);
	CHECK_INT(peer->ended_us - start, 5000U * MS);
	omb_server_close(&server);

	/* Bytes one by one do not extend the time. */
	begin(2, &(const struct omb_server_settings){.send_ms = 30});
	peer = connect_peer(0);
	peer->send_max = 1;
	ask(peer, 1, 1);
	for (start = sim.now_us; peer->state == SIM_CONNECTED && sim.now_us - start < 1000U * MS;
	     sim.now_us += 10U * MS) {
		CHECK_INT(omb_server_step(&server), OMB_OK);
	}
	CHECK_INT(peer->state, SIM_CLOSED);
	CHECK_INT(peer->ended_us - start, 30U * MS);
	CHECK_INT(peer->received_count, 4);
	omb_server_close(&server);
}

static void an_idle_client_is_closed_only_if_the_caller_set_a_limit(void)
{
	struct sim_peer *peer;
	uint64_t start;

	begin(2, NULL);
	peer = connect_peer(0);
	run_for(3600U * 1000U);
	CHECK_INT(peer->state, SIM_CONNECTED);
	CHECK(omb_server_deadline(&server) == OMB_NEVER);
	omb_server_close(&server);

	begin(2, &(const struct omb_server_settings){.idle_ms = 400});
	peer = connect_peer(0);
	run_for(300);
	ask(peer, 1, 1); /* begins the time again */
	run_for(0);
	start = sim.now_us;
	run_for(1000);
	CHECK_INT(peer->state, SIM_CLOSED);
	CHECK_INT(peer->ended_us - start, 400U * MS);
	/* Also without any request. */
	peer = connect_peer(1);
	start = sim.now_us;
	run_for(1000);
	CHECK_INT(peer->state, SIM_CLOSED);
	CHECK_INT(peer->ended_us - start, 400U * MS);
	omb_server_close(&server);
}

/* The program did not step for a while. What has arrived counts before the time. */
static void what_has_arrived_counts_also_after_the_limit(void)
{
	uint8_t request[REQUEST_LEN];
	struct sim_peer *peer;

	begin(2, &(const struct omb_server_settings){.idle_ms = 500, .byte_gap_ms = 100});
	peer = connect_peer(0);
	make_request(request, 3, 3);
	sim_peer_sends(&sim, peer, request, 6, 0U, 0U);
	run_for(0);
	sim_peer_sends(&sim, peer, &request[6], 6, 10U * MS, 0U);
	sim.now_us += 60000U * MS;
	CHECK_INT(omb_server_step(&server), OMB_OK);
	CHECK(has_reply(peer, 3, 3));
	ask(peer, 4, 4);
	sim.now_us += 60000U * MS;
	CHECK_INT(omb_server_step(&server), OMB_OK);
	CHECK(has_reply(peer, 4, 4));
	/* A reply that the client could take only after the limit. */
	peer->send_free_us = sim.now_us + 10U * MS;
	ask(peer, 5, 5);
	CHECK_INT(omb_server_step(&server), OMB_OK);
	sim.now_us += 60000U * MS;
	CHECK_INT(omb_server_step(&server), OMB_OK);
	CHECK(has_reply(peer, 5, 5));
	CHECK_INT(peer->state, SIM_CONNECTED);
	omb_server_close(&server);
}

static enum omb_result read_slowly(const struct omb_access *access,
				   enum omb_table table, uint16_t address,
				   uint16_t quantity, uint16_t *values)
{
	sim.now_us += 8000U * MS;
	return look_at_access(access, table, address, quantity, values);
}

/* The time of the application's own functions is not the client's. */
static void a_slow_callback_costs_no_client_its_connection(void)
{
	static const struct omb_server_callbacks slow = {.read_registers = read_slowly};

	begin(2, &(const struct omb_server_settings){.callbacks = &slow});
	connect_peers(2);
	for (unsigned int i = 0U; i < 2U; i++) {
		uint8_t request[REQUEST_LEN];

		sim.peers[i].send_max = 6;
		make_request(request, 1, 1);
		sim_peer_sends(&sim, &sim.peers[i], request, sizeof(request), 0U, 0U);
	}
	run_for(100);
	for (unsigned int i = 0U; i < 2U; i++) {
		CHECK_INT(sim.peers[i].received_count, REPLY_LEN);
		CHECK_INT(sim.peers[i].state, SIM_CONNECTED);
	}
	omb_server_close(&server);
}

/* New clients */

static void a_place_that_became_free_is_used_again(void)
{
	begin(1, NULL);
	connect_peers(1);
	sim.peers[0].closed_us = sim.now_us;
	sim.peers[1].arrives_us = sim.now_us;
	run_for(0);
	CHECK_INT(sim.peers[0].state, SIM_CLOSED);
	CHECK_INT(sim.peers[1].state, SIM_CONNECTED);
	ask(&sim.peers[1], 1, 1);
	run_for(0);
	CHECK(has_reply(&sim.peers[1], 1, 1));
	omb_server_close(&server);
}

/* SEC-3 */
static void a_new_client_gets_the_place_that_was_idle_longest(void)
{
	begin(3, NULL);
	connect_peers(3);
	run_for(1000);
	ask(&sim.peers[0], 1, 1);
	run_for(1000);
	ask(&sim.peers[2], 1, 1);
	/* The second client never asked, so it was idle since it came, at the start of these. */
	run_for(57999);
	CHECK_INT(connect_peer(3)->state, SIM_REJECTED);
	run_for(1);
	CHECK_INT(connect_peer(4)->state, SIM_CONNECTED);
	CHECK_INT(sim.peers[0].state, SIM_CONNECTED);
	CHECK_INT(sim.peers[1].state, SIM_CLOSED);
	CHECK_INT(sim.peers[2].state, SIM_CONNECTED);
	ask(&sim.peers[4], 9, 9);
	run_for(0);
	CHECK(has_reply(&sim.peers[4], 9, 9));
	run_for(1000);
	CHECK_INT(connect_peer(5)->state, SIM_CONNECTED);
	CHECK_INT(sim.peers[0].state, SIM_CLOSED);
	CHECK_INT(sim.peers[2].state, SIM_CONNECTED);
	omb_server_close(&server);
}

static void a_working_client_keeps_its_place(void)
{
	uint8_t request[REQUEST_LEN];

	/* In the middle of a request or a reply, and with a request that has just come. */
	begin(3, &(const struct omb_server_settings){
			 .replace_idle_ms = 50, .whole_message_ms = 9000, .send_ms = 9000});
	connect_peers(3);
	run_for(100);
	make_request(request, 1, 1);
	sim_peer_sends(&sim, &sim.peers[0], request, 8, 0U, 0U);
	sim.peers[1].send_free_us = OMB_NEVER;
	ask(&sim.peers[1], 1, 1);
	run_for(200);
	ask(&sim.peers[2], 2, 2);
	CHECK_INT(connect_peer(3)->state, SIM_REJECTED);
	CHECK(has_reply(&sim.peers[2], 2, 2));
	run_for(50);
	CHECK_INT(connect_peer(4)->state, SIM_CONNECTED);
	CHECK_INT(sim.peers[2].state, SIM_CLOSED);
	omb_server_close(&server);
}

static struct omb_peer_address refused_address;
static unsigned int accept_calls;

static bool refuse_one(void *context, const struct omb_peer_address *peer)
{
	CHECK(context == &tables);
	accept_calls++;
	return peer->family != refused_address.family ||
	       memcmp(peer->bytes, refused_address.bytes, sizeof(peer->bytes)) != 0;
}

/* SEC-4: before anything is read, and without a cost for a good client. */
static void the_application_refuses_a_client_by_its_address(void)
{
	begin(1,
	      &(const struct omb_server_settings){.callbacks = &omb_table_callbacks,
						  .context = &tables,
						  .accept = refuse_one,
						  .replace_idle_ms = 1});
	refused_address = sim.peers[1].address;
	accept_calls = 0U;
	connect_peers(1);
	run_for(1000);
	ask(&sim.peers[1], 1, 1);
	CHECK_INT(connect_peer(1)->state, SIM_REJECTED);
	CHECK_INT(sim.peers[1].taken, 0);
	CHECK_INT(sim.peers[0].state, SIM_CONNECTED);
	CHECK_INT(connect_peer(2)->state, SIM_CONNECTED);
	CHECK_INT(sim.peers[0].state, SIM_CLOSED);
	CHECK_INT(accept_calls, 3);
	omb_server_close(&server);
}

static void one_step_takes_at_most_one_new_client(void)
{
	begin(4, NULL);
	for (unsigned int i = 0U; i < 4U; i++) {
		sim.peers[i].arrives_us = sim.now_us;
	}
	for (unsigned int i = 0U; i < 4U; i++) {
		CHECK_INT(omb_server_step(&server), OMB_OK);
		for (unsigned int j = 0U; j < 4U; j++) {
			CHECK_INT(sim.peers[j].state, j <= i ? SIM_CONNECTED : SIM_COMING);
		}
	}
	omb_server_close(&server);
}

/* Without a pause, the client that waits would end every wait at once. */
static void without_a_descriptor_the_server_pauses_and_goes_on(void)
{
	static const unsigned int pauses_ms[] = {100, 200, 400, 800, 1000, 1000};
	struct sim_peer *peer;
	uint64_t due;

	begin(3, NULL);
	peer = connect_peer(0);
	for (unsigned int round = 0U; round < 2U; round++) {
		unsigned int newcomer = round + 1U;

		sim.accept_error = OMB_ERROR_BUSY;
		sim.peers[newcomer].arrives_us = sim.now_us;
		sim.accepts = 0U;
		CHECK_INT(omb_server_step(&server), OMB_OK);
		CHECK_INT(sim.accepts, 1);
		due = sim.now_us;
		for (unsigned int i = 0U; i < 6U; i++) {
			due += pauses_ms[i] * MS;
			CHECK_INT(omb_server_deadline(&server), due);
			CHECK(sim_server_next_event(&sim) == OMB_NEVER);
			ask(peer, (uint16_t)i, 1);
			run_until(due - 1U);
			CHECK(has_reply(peer, (uint16_t)i, 1));
			CHECK_INT(sim.accepts, i + 1U);
			run_until(due);
			CHECK_INT(sim.accepts, i + 2U);
		}
		sim.accept_error = OMB_OK;
		run_for(1000);
		CHECK_INT(sim.peers[newcomer].state, SIM_CONNECTED);
		CHECK(omb_server_deadline(&server) == OMB_NEVER);
	}
	omb_server_close(&server);
}

/* Faults */

static void a_fault_of_one_client_closes_only_its_connection(void)
{
	static const uint8_t broken[][6] = {
		{0x00, 0x01, 0x00, 0x07, 0x00, 0x06}, /* protocol identifier */
		{0x00, 0x01, 0x00, 0x00, 0x00, 0x01}, /* length without a PDU */
		{0x00, 0x01, 0x00, 0x00, 0x00, 0xFF}, /* length above the largest */
	};
	const unsigned int kinds = sizeof(broken) / sizeof(broken[0]) + 5U;

	for (unsigned int kind = 0U; kind < kinds; kind++) {
		uint8_t request[REQUEST_LEN];
		struct sim_peer *bad;

		begin(2, NULL);
		connect_peers(2);
		bad = &sim.peers[0];
		make_request(request, 1, 1);
		if (kind == 0U) {
			bad->receive_error = OMB_ERROR_SYSTEM;
		} else if (kind == 1U) {
			bad->closed_us = sim.now_us;
		} else if (kind == 2U) {
			sim_peer_sends(&sim, bad, request, 9, 0U, 0U);
			bad->closed_us = sim.now_us;
		} else if (kind <= 4U) {
			bad->send_error = kind == 3U ? OMB_ERROR_CLOSED
						     : OMB_ERROR_SYSTEM;
			ask(bad, 1, 1);
		} else {
			sim_peer_sends(&sim, bad, broken[kind - 5U], 6, 0U, 0U);
		}
		ask(&sim.peers[1], 2, 2);
		CHECK_INT(omb_server_step(&server), OMB_OK);
		CHECK_INT(bad->state, SIM_CLOSED);
		CHECK_INT(bad->received_count, 0);
		CHECK(has_reply(&sim.peers[1], 2, 2));
		CHECK_INT(sim.peers[1].state, SIM_CONNECTED);
		/* The next client at this place starts anew. */
		CHECK_INT(connect_peer(2)->state, SIM_CONNECTED);
		CHECK_INT(sim.peers[2].channel, bad->channel);
		ask(&sim.peers[2], 3, 3);
		run_for(0);
		CHECK(has_reply(&sim.peers[2], 3, 3));
		omb_server_close(&server);
	}
}

/* A client that sends its request and then ends its own direction still gets the reply. */
static void a_client_that_closes_after_its_request_gets_the_reply(void)
{
	struct sim_peer *peer;

	begin(1, NULL);
	peer = connect_peer(0);
	ask(peer, 1, 1);
	ask(peer, 2, 2);
	peer->closed_us = sim.now_us;
	run_for(0);
	CHECK_INT(peer->received_count, 2U * REPLY_LEN);
	CHECK(has_reply(peer, 2, 2));
	CHECK_INT(peer->state, SIM_CLOSED);
	omb_server_close(&server);
}

static void a_fault_of_the_listener_is_the_result_and_the_clients_go_on(void)
{
	begin(2, NULL);
	connect_peers(1);
	sim.accept_error = OMB_ERROR_SYSTEM;
	sim.peers[1].arrives_us = sim.now_us;
	ask(&sim.peers[0], 1, 1);
	CHECK_INT(omb_server_step(&server), OMB_ERROR_SYSTEM);
	CHECK(has_reply(&sim.peers[0], 1, 1));
	ask(&sim.peers[0], 2, 2);
	CHECK_INT(omb_server_run(&server, 10), OMB_ERROR_SYSTEM);
	CHECK(has_reply(&sim.peers[0], 2, 2));
	omb_server_close(&server);
}

/* Who is connected */

static struct {
	unsigned int count;
	struct omb_peer_address peers[8];
	enum omb_result reasons[8];
	bool was_closed; /* each connection was closed before its notice */
} lost;

static void note_closed(void *context, const struct omb_peer_address *peer, enum omb_result reason)
{
	CHECK(context == &tables);
	for (unsigned int i = 0U; i < SIM_PEERS; i++) {
		if (sim.peers[i].address.port == peer->port && sim.peers[i].state != SIM_CLOSED) {
			lost.was_closed = false;
		}
	}
	if (lost.count < 8U) {
		lost.peers[lost.count] = *peer;
		lost.reasons[lost.count] = reason;
	}
	lost.count++;
}

/* The server tells each client that it loses. The settings need no data. */
static void begin_noting(size_t connection_count, struct omb_server_settings settings)
{
	settings.callbacks = &omb_table_callbacks;
	settings.context = &tables;
	settings.closed = note_closed;
	memset(&lost, 0, sizeof(lost));
	lost.was_closed = true;
	begin(connection_count, &settings);
}

static void check_lost(unsigned int number, unsigned int peer, enum omb_result reason)
{
	CHECK(lost.count > number);
	CHECK(lost.was_closed);
	CHECK_INT(lost.peers[number].port, sim.peers[peer].address.port);
	CHECK_BYTES(lost.peers[number].bytes, sim.peers[peer].address.bytes, 16);
	CHECK_INT(lost.reasons[number], reason);
}

static void each_lost_client_is_told_once_with_the_reason(void)
{
	static const uint8_t wrong_protocol[] = {0x00, 0x01, 0x00, 0x07, 0x00, 0x06};
	static const uint8_t wrong_length[] = {0x00, 0x01, 0x00, 0x00, 0x00, 0x01};

	begin_noting(8, (struct omb_server_settings){.whole_message_ms = 70, .send_ms = 90});
	connect_peers(8);
	ask(&sim.peers[0], 1, 1);
	run_for(0);
	CHECK_INT(lost.count, 0);
	sim.peers[0].closed_us = sim.now_us;
	run_for(0);
	CHECK_INT(lost.count, 1);
	check_lost(0, 0, OMB_ERROR_CLOSED);
	sim.peers[1].receive_error = OMB_ERROR_SYSTEM;
	run_for(0);
	check_lost(1, 1, OMB_ERROR_SYSTEM);
	sim_peer_sends(&sim, &sim.peers[2], wrong_protocol, sizeof(wrong_protocol), 0U, 0U);
	run_for(0);
	check_lost(2, 2, OMB_ERROR_PROTOCOL_ID);
	sim_peer_sends(&sim, &sim.peers[3], wrong_length, sizeof(wrong_length), 0U, 0U);
	run_for(0);
	check_lost(3, 3, OMB_ERROR_LENGTH_FIELD);
	sim_peer_sends(&sim, &sim.peers[4], wrong_length, 3, 0U, 0U); /* and no more */
	run_for(100);
	check_lost(4, 4, OMB_ERROR_TIMEOUT);
	sim.peers[5].send_free_us = OMB_NEVER;
	ask(&sim.peers[5], 1, 1);
	run_for(100);
	check_lost(5, 5, OMB_ERROR_TIMEOUT);
	CHECK_INT(lost.count, 6);
	omb_server_close(&server);
	check_lost(6, 6, OMB_ERROR_CLOSED);
	check_lost(7, 7, OMB_ERROR_CLOSED);
	CHECK_INT(lost.count, 8);
	omb_server_close(&server);
	CHECK_INT(lost.count, 8);
}

static void a_client_that_loses_its_place_is_told_and_a_refused_one_is_not(void)
{
	begin_noting(1, (struct omb_server_settings){.replace_idle_ms = 50});
	connect_peers(1);
	CHECK_INT(connect_peer(1)->state, SIM_REJECTED);
	CHECK_INT(lost.count, 0);
	run_for(50);
	CHECK_INT(connect_peer(2)->state, SIM_CONNECTED);
	CHECK_INT(lost.count, 1);
	check_lost(0, 0, OMB_ERROR_TIMEOUT);
	omb_server_close(&server);
	CHECK_INT(lost.count, 2);
	check_lost(1, 2, OMB_ERROR_CLOSED);
}

static bool is_peer(size_t channel, unsigned int number)
{
	const struct omb_peer_address *peer = omb_server_peer(&server, channel);

	return peer != NULL && peer->family == 4U && peer->port == sim.peers[number].address.port;
}

static void the_server_tells_who_is_connected(void)
{
	server = (struct omb_server){0};
	CHECK(omb_server_peer(&server, 0) == NULL);

	begin(3, NULL);
	CHECK(omb_server_peer(&server, 0) == NULL);
	connect_peers(2);
	CHECK(is_peer(0, 0));
	CHECK(is_peer(1, 1));
	CHECK(omb_server_peer(&server, 2) == NULL);
	CHECK(omb_server_peer(&server, 3) == NULL);
	CHECK(omb_server_peer(&server, OMB_LISTENER) == NULL);
	/* Also while a reply waits. */
	sim.peers[1].send_free_us = OMB_NEVER;
	ask(&sim.peers[1], 1, 1);
	run_for(0);
	CHECK(is_peer(1, 1));

	sim.peers[0].closed_us = sim.now_us;
	run_for(0);
	CHECK(omb_server_peer(&server, 0) == NULL);
	CHECK(is_peer(1, 1));
	connect_peer(2);
	CHECK(is_peer(0, 2));
	omb_server_close(&server);
	CHECK(omb_server_peer(&server, 0) == NULL);
}

/* The lock (SRV-4) */

static struct {
	int depth;
	unsigned int pairs;
	unsigned int accesses;
} lock;

static void take_lock(void *context)
{
	CHECK(context == &lock);
	CHECK_INT(lock.depth, 0);
	lock.depth++;
}

static void give_lock(void *context)
{
	CHECK(context == &lock);
	CHECK_INT(lock.depth, 1);
	lock.depth--;
	lock.pairs++;
}

static enum omb_result read_locked(const struct omb_access *access,
				   enum omb_table table, uint16_t address,
				   uint16_t quantity, uint16_t *values)
{
	CHECK_INT(lock.depth, 1);
	lock.accesses++;
	return look_at_access(access, table, address, quantity, values);
}

static enum omb_result write_locked(const struct omb_access *access, uint16_t address,
				    uint16_t quantity, const uint16_t *values)
{
	(void)access;
	(void)address;
	(void)quantity;
	(void)values;
	CHECK_INT(lock.depth, 1);
	lock.accesses++;
	return OMB_SERVER_DEVICE_BUSY;
}

static void one_lock_holds_for_the_whole_request(void)
{
	static const struct omb_server_callbacks locked = {.read_registers = read_locked,
							   .write_registers = write_locked};
	static const uint8_t mask_write[] = {0, 1, 0, 0, 0, 8, 1, 0x16, 0, 0, 0, 0, 0, 0};
	static const uint8_t unknown[] = {0, 1, 0, 0, 0, 2, 1, 0x41};
	struct sim_peer *peer;

	memset(&lock, 0, sizeof(lock));
	begin(1, &(const struct omb_server_settings){.callbacks = &locked,
						     .context = &lock,
						     .begin = take_lock,
						     .end = give_lock});
	peer = connect_peer(0);
	CHECK_INT(lock.pairs, 0);
	sim_peer_sends(&sim, peer, mask_write, sizeof(mask_write), 0U, 0U);
	run_for(0);
	CHECK_INT(lock.accesses, 2);
	CHECK_INT(lock.pairs, 1);
	CHECK_INT(lock.depth, 0);
	/* Also for a request that needs no callback. */
	sim_peer_sends(&sim, peer, unknown, sizeof(unknown), 0U, 0U);
	run_for(0);
	CHECK_INT(lock.accesses, 2);
	CHECK_INT(lock.pairs, 2);
	omb_server_close(&server);
}

/* Trace (API-8) */

static struct {
	unsigned int count;
	struct omb_trace_event events[8];
	uint8_t data[8][OMB_TCP_FRAME_MAX];
} trace;

static void record(void *context, const struct omb_trace_event *event)
{
	CHECK(context == &trace);
	CHECK(trace.count < 8U && event->length > 0U && event->length <= OMB_TCP_FRAME_MAX);
	trace.events[trace.count] = *event;
	memcpy(trace.data[trace.count], event->data, event->length);
	trace.count++;
}

static void check_event(unsigned int number, size_t channel, bool sent,
			enum omb_result result, uint64_t time_us, const uint8_t *data,
			size_t length)
{
	const struct omb_trace_event *event = &trace.events[number];

	CHECK(number < trace.count);
	CHECK_INT(event->channel, channel);
	CHECK_INT(event->sent, sent);
	CHECK_INT(event->result, result);
	CHECK_INT(event->time_us, time_us);
	CHECK_INT(event->length, length);
	CHECK_BYTES(trace.data[number], data, length);
}

static void the_trace_gets_each_frame_and_each_dropped_part(void)
{
	uint8_t request[REQUEST_LEN];
	uint8_t reply[REPLY_LEN];
	struct sim_peer *peer;
	uint64_t start;

	memset(&trace, 0, sizeof(trace));
	begin(2,
	      &(const struct omb_server_settings){.trace = record, .trace_context = &trace});
	connect_peers(2);
	peer = &sim.peers[1];
	make_request(request, 1, 1);
	make_reply(reply, 1, 1);
	peer->send_free_us = sim.now_us + 20U * MS;
	start = sim.now_us;
	ask(peer, 1, 1);
	run_for(30);
	CHECK_INT(trace.count, 2);
	check_event(0, peer->channel, false, OMB_OK, start, request, sizeof(request));
	check_event(1, peer->channel, true, OMB_OK, start + 20U * MS, reply, sizeof(reply));

	start = sim.now_us;
	sim_peer_sends(&sim, peer, request, 10, 0U, 0U);
	sim_peer_sends(&sim, &sim.peers[0], request, 4, 0U, 0U);
	sim.peers[0].closed_us = sim.now_us;
	run_for(6000);
	CHECK_INT(trace.count, 4);
	check_event(2, sim.peers[0].channel, false, OMB_ERROR_CLOSED, start, request, 4);
	check_event(3, peer->channel, false, OMB_ERROR_TIMEOUT, start + 5000U * MS, request,
		    10);
	omb_server_close(&server);
	CHECK_INT(trace.count, 4);
}

/* Open, close, run */

static void wrong_arguments_are_refused(void)
{
	static const struct omb_server_settings good = {.callbacks =
								&omb_table_callbacks,
							.context = &tables,
							.connections = connections,
							.connection_count = 2};
	struct omb_transport_ops client_ops = sim_server_ops;
	struct omb_server_settings bad;

	sim_server_init(&sim, 2);
	CHECK_INT(omb_server_open(NULL, &sim.transport, &good), OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_server_open(&server, NULL, &good), OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_server_open(&server, &sim.transport, NULL), OMB_ERROR_ARGUMENT);
	bad = good;
	bad.callbacks = NULL;
	CHECK_INT(omb_server_open(&server, &sim.transport, &bad), OMB_ERROR_ARGUMENT);
	bad = good;
	bad.connections = NULL;
	CHECK_INT(omb_server_open(&server, &sim.transport, &bad), OMB_ERROR_ARGUMENT);
	bad = good;
	bad.connection_count = 0;
	CHECK_INT(omb_server_open(&server, &sim.transport, &bad), OMB_ERROR_ARGUMENT);
	/* More connections than the transport has channels. */
	bad.connection_count = 3;
	CHECK_INT(omb_server_open(&server, &sim.transport, &bad), OMB_ERROR_ARGUMENT);
	/* The transport of a client. */
	client_ops.accept = NULL;
	sim.transport.ops = &client_ops;
	CHECK_INT(omb_server_open(&server, &sim.transport, &good),
		  OMB_ERROR_ARGUMENT);
	/* A transport that could not be prepared. */
	sim.transport.ops = NULL;
	CHECK_INT(omb_server_open(&server, &sim.transport, &good),
		  OMB_ERROR_ARGUMENT);
	sim.transport.ops = &sim_server_ops;
	/* A serial line needs a unit. */
	sim.transport.framing = OMB_FRAMING_RTU;
	CHECK_INT(omb_server_open(&server, &sim.transport, &good),
		  OMB_ERROR_ARGUMENT);
	CHECK(!sim.listening);
	CHECK_INT(omb_server_step(&server), OMB_ERROR_NOT_OPEN);
}

static void a_server_that_is_not_open_does_nothing(void)
{
	const struct omb_server_settings settings = {.callbacks =
							     &omb_table_callbacks,
						     .context = &tables,
						     .connections = connections,
						     .connection_count = 2};

	server = (struct omb_server){0};
	CHECK_INT(omb_server_step(&server), OMB_ERROR_NOT_OPEN);
	CHECK_INT(omb_server_run(&server, 1000), OMB_ERROR_NOT_OPEN);
	CHECK(omb_server_deadline(&server) == OMB_NEVER);
	omb_server_close(&server);

	/* The port is in use. */
	sim_server_init(&sim, 2);
	sim.open_result = OMB_ERROR_SYSTEM;
	CHECK_INT(omb_server_open(&server, &sim.transport, &settings),
		  OMB_ERROR_SYSTEM);
	CHECK_INT(omb_server_step(&server), OMB_ERROR_NOT_OPEN);
	omb_server_close(&server);
	/* The same server and transport, later. */
	sim.open_result = OMB_OK;
	CHECK_INT(omb_server_open(&server, &sim.transport, &settings), OMB_OK);
	CHECK_INT(omb_server_step(&server), OMB_OK);
	omb_server_close(&server);
}

static void close_ends_all_connections_and_allows_a_new_start(void)
{
	begin(3, NULL);
	connect_peers(2);
	sim.peers[0].send_free_us = OMB_NEVER;
	ask(&sim.peers[0], 1, 1);
	run_for(0);
	omb_server_close(&server);
	CHECK(!sim.listening);
	CHECK_INT(sim.listener_events, 0);
	CHECK_INT(sim.peers[0].state, SIM_CLOSED);
	CHECK_INT(sim.peers[1].state, SIM_CLOSED);
	omb_server_close(&server);

	begin(1, NULL);
	connect_peers(1);
	CHECK_INT(sim.peers[0].channel, 0);
	ask(&sim.peers[0], 1, 1);
	run_for(0);
	CHECK(has_reply(&sim.peers[0], 1, 1));
	omb_server_close(&server);
}

static void check_that_others_are_refused(void)
{
	const struct omb_server_settings settings = {.callbacks =
							     &omb_table_callbacks,
						     .context = &tables,
						     .connections = connections,
						     .connection_count = 2};
	struct omb_server other = {0};

	CHECK_INT(omb_server_open(&other, &sim.transport, &settings),
		  OMB_ERROR_ALREADY_OPEN);
	omb_server_close(&other);
}

/* Another server on the transport must not take the clients and connections of this one. */
static void a_transport_belongs_to_one_server_until_that_closes(void)
{
	begin(2, NULL);
	connect_peers(1);
	check_that_others_are_refused();
	ask(&sim.peers[0], 1, 1);
	run_for(0);
	CHECK(has_reply(&sim.peers[0], 1, 1));
	CHECK(sim.listening);
	/* Its listener has failed, but it is not closed. */
	sim.accept_error = OMB_ERROR_SYSTEM;
	sim.peers[1].arrives_us = sim.now_us;
	CHECK_INT(omb_server_step(&server), OMB_ERROR_SYSTEM);
	check_that_others_are_refused();
	omb_server_close(&server);
	begin(1, NULL);
	omb_server_close(&server);
}

/* A listener that needs time, as the interface allows. */
static void a_listener_that_opens_slowly_is_waited_for(void)
{
	const struct omb_server_settings settings = {.callbacks =
							     &omb_table_callbacks,
						     .context = &tables,
						     .connections = connections,
						     .connection_count = 2};

	sim_server_init(&sim, 2);
	sim.open_result = OMB_PENDING;
	server = (struct omb_server){0};
	CHECK_INT(omb_server_open(&server, &sim.transport, &settings), OMB_OK);
	CHECK_INT(omb_server_step(&server), OMB_OK);
	CHECK(sim.listener_events != 0U);
	CHECK_INT(sim.accepts, 0);
	check_that_others_are_refused();
	CHECK(sim.listener_events != 0U);
	sim.open_result = OMB_OK;
	CHECK_INT(connect_peer(0)->state, SIM_CONNECTED);
	omb_server_close(&server);
}

static void run_waits_for_something_to_do_and_not_longer(void)
{
	struct sim_peer *peer;
	uint64_t start;

	begin(1, &(const struct omb_server_settings){.idle_ms = 700});
	start = sim.now_us;
	CHECK_INT(omb_server_run(&server, 250), OMB_OK);
	CHECK_INT(sim.now_us - start, 250U * MS);
	CHECK_INT(omb_server_run(&server, 0), OMB_OK);
	CHECK_INT(sim.now_us - start, 250U * MS);
	/* A new client, its request, then a time limit end the wait. */
	peer = &sim.peers[0];
	peer->arrives_us = sim.now_us + 30U * MS;
	start = sim.now_us;
	CHECK_INT(omb_server_run(&server, 1000), OMB_OK);
	CHECK_INT(sim.now_us - start, 30U * MS);
	CHECK_INT(peer->state, SIM_CONNECTED);
	ask(peer, 1, 1);
	CHECK_INT(omb_server_run(&server, 1000), OMB_OK);
	CHECK_INT(sim.now_us - start, 30U * MS);
	CHECK(has_reply(peer, 1, 1));
	CHECK_INT(omb_server_run(&server, UINT32_MAX), OMB_OK);
	CHECK_INT(sim.now_us - start, 730U * MS);
	CHECK_INT(peer->state, SIM_CLOSED);
	omb_server_close(&server);
}

static void a_connection_fits_into_one_kibibyte(void)
{
	/* QUA-6, on a 64-bit host; a 32-bit target needs less. */
	CHECK(sizeof(struct omb_server_connection) <= 704U);
}

int main(void)
{
	RUN(a_request_gets_its_reply);
	RUN(the_callbacks_see_the_unit_and_the_client);
	RUN(a_refused_request_gets_an_exception_and_the_connection_stays);
	RUN(requests_that_arrive_together_are_answered_in_order);
	RUN(single_bytes_make_whole_messages);
	RUN(a_stalled_client_does_not_delay_the_others);
	RUN(each_step_serves_every_client_once_and_begins_with_the_next);
	RUN(a_request_that_stops_or_trickles_in_ends_the_connection);
	RUN(the_gap_limit_counts_from_byte_to_byte);
	RUN(a_client_that_takes_no_reply_loses_its_connection);
	RUN(an_idle_client_is_closed_only_if_the_caller_set_a_limit);
	RUN(what_has_arrived_counts_also_after_the_limit);
	RUN(a_slow_callback_costs_no_client_its_connection);
	RUN(a_place_that_became_free_is_used_again);
	RUN(a_new_client_gets_the_place_that_was_idle_longest);
	RUN(a_working_client_keeps_its_place);
	RUN(the_application_refuses_a_client_by_its_address);
	RUN(one_step_takes_at_most_one_new_client);
	RUN(without_a_descriptor_the_server_pauses_and_goes_on);
	RUN(a_fault_of_one_client_closes_only_its_connection);
	RUN(a_client_that_closes_after_its_request_gets_the_reply);
	RUN(a_fault_of_the_listener_is_the_result_and_the_clients_go_on);
	RUN(each_lost_client_is_told_once_with_the_reason);
	RUN(a_client_that_loses_its_place_is_told_and_a_refused_one_is_not);
	RUN(the_server_tells_who_is_connected);
	RUN(one_lock_holds_for_the_whole_request);
	RUN(the_trace_gets_each_frame_and_each_dropped_part);
	RUN(wrong_arguments_are_refused);
	RUN(a_server_that_is_not_open_does_nothing);
	RUN(close_ends_all_connections_and_allows_a_new_start);
	RUN(a_transport_belongs_to_one_server_until_that_closes);
	RUN(a_listener_that_opens_slowly_is_waited_for);
	RUN(run_waits_for_something_to_do_and_not_longer);
	RUN(a_connection_fits_into_one_kibibyte);
	return check_result();
}
