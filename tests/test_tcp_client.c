/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The client on a simulated TCP connection when something goes wrong: time limits, late replies,
 * closed connections, retries. Also the trace. The clock is simulated, so each time is exact.
 */
#include "check.h"
#include "sim_transport.h"
#include <omnimodbus/client.h>

#define MS 1000U

static struct sim sim;
static struct omnimodbus_client client;
static uint16_t value;

/* The reply to a request that reads one register: the value is its address. */
static size_t reply_to(uint8_t *reply, const uint8_t *frame)
{
	const uint8_t *request = &frame[OMNIMODBUS_TCP_HEADER_LENGTH];
	const uint8_t pdu[] = {0x03, 0x02, request[1], request[2]};

	memcpy(&reply[OMNIMODBUS_TCP_HEADER_LENGTH], pdu, sizeof(pdu));
	return omnimodbus_tcp_frame_finish(reply, OMNIMODBUS_TCP_FRAME_MAX,
					   (uint16_t)(frame[0] << 8 | frame[1]), frame[6],
					   sizeof(pdu));
}

static void answer(struct sim *peer, const uint8_t *frame, size_t length)
{
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];

	(void)length;
	length = reply_to(reply, frame);
	sim_peer_sends(peer, reply, length, 0U, 0U);
}

static void answer_after_500_ms(struct sim *peer, const uint8_t *frame, size_t length)
{
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];

	(void)length;
	sim_peer_sends(peer, reply, reply_to(reply, frame), 500U * MS, 0U);
}

/* Opens the client on a fresh simulation; set up more in sim before the first request. */
static void begin(const struct omnimodbus_client_settings *settings)
{
	sim_init(&sim);
	client = (struct omnimodbus_client){0};
	value = 0x7777U;
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport, settings), OMNIMODBUS_OK);
}

static enum omnimodbus_result read_one(uint16_t address)
{
	return omnimodbus_read_holding_registers(&client, 0xFF, address, 1, &value);
}

static enum omnimodbus_result start_read(uint16_t address)
{
	const struct omnimodbus_request request = {.unit = 0xFF,
						   .function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						   .address = address,
						   .quantity = 1,
						   .registers = &value};

	return omnimodbus_client_start(&client, &request);
}

/* Runs a request that must fail, and returns how long that took. */
static uint64_t time_until(enum omnimodbus_result expected)
{
	uint64_t start = sim.now_us;

	CHECK_INT(read_one(1), expected);
	CHECK_INT(value, 0x7777);
	return sim.now_us - start;
}

/* Time limits */

static void a_silent_peer_ends_the_request_and_keeps_the_connection(void)
{
	begin(NULL);
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 1000U * MS);
	CHECK_INT(sim.closes, 0);
	sim.on_request = answer;
	CHECK_INT(read_one(0x55), OMNIMODBUS_OK);
	CHECK_INT(value, 0x55);
	omnimodbus_client_close(&client);

	begin(&(const struct omnimodbus_client_settings){.reply_ms = 30});
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 30U * MS);
	omnimodbus_client_close(&client);
}

static void a_connection_that_does_not_come_ends_the_request(void)
{
	sim_init(&sim);
	sim.script[0].delay_us = OMNIMODBUS_NEVER;
	client = (struct omnimodbus_client){0};
	value = 0x7777U;
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport, NULL), OMNIMODBUS_OK);
	/* The limit starts with the request: nobody waited before. */
	sim.now_us += 60000U * MS;
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 5000U * MS);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);

	sim_init(&sim);
	sim.script[0].delay_us = OMNIMODBUS_NEVER;
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport,
					 &(const struct omnimodbus_client_settings){.connect_ms =
											    70}),
		  OMNIMODBUS_OK);
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 70U * MS);
	omnimodbus_client_close(&client);
}

static void the_first_request_waits_for_the_connection(void)
{
	sim_init(&sim);
	sim.script[0].delay_us = 400U * MS;
	sim.on_request = answer;
	client = (struct omnimodbus_client){0};
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(sim.waits, 0);
	CHECK_INT(read_one(9), OMNIMODBUS_OK);
	CHECK_INT(value, 9);
	CHECK_INT(sim.opens, 1);
	omnimodbus_client_close(&client);
}

static void a_peer_that_takes_nothing_ends_the_request(void)
{
	begin(NULL);
	sim.send_free_us = OMNIMODBUS_NEVER;
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 1000U * MS);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);
}

/* The server has a part of the request, and the next request would continue it. */
static void a_request_that_is_sent_in_part_closes_the_connection(void)
{
	begin(NULL);
	sim.send_max = 5;
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	CHECK_INT(sim.sent_count, 5);
	sim.send_free_us = OMNIMODBUS_NEVER;
	sim.now_us += 1000U * MS;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);
}

static void bytes_one_by_one_do_not_extend_the_limit(void)
{
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];
	uint64_t start;

	begin(NULL);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	start = sim.now_us;
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	}
	/* 11 bytes, the first after 900 ms and then one each second. */
	(void)reply_to(reply, sim.sent);
	sim_peer_sends(&sim, reply, 11, 900U * MS, 1000U * MS);
	while (omnimodbus_client_step(&client) == OMNIMODBUS_PENDING) {
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	CHECK_INT(sim.now_us - start, 5900U * MS);
	CHECK_INT(sim.closes, 1);
	CHECK_INT(value, 0x7777);
	omnimodbus_client_close(&client);
}

static void answer_with_gaps_of_90_ms(struct sim *peer, const uint8_t *frame, size_t length)
{
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];

	(void)length;
	sim_peer_sends(peer, reply, reply_to(reply, frame), 0U, 90U * MS);
}

static void the_gap_limit_counts_from_byte_to_byte(void)
{
	begin(&(const struct omnimodbus_client_settings){.reply_gap_ms = 91});
	sim.on_request = answer_with_gaps_of_90_ms;
	CHECK_INT(read_one(5), OMNIMODBUS_OK);
	omnimodbus_client_close(&client);

	begin(&(const struct omnimodbus_client_settings){.reply_gap_ms = 89});
	sim.on_request = answer_with_gaps_of_90_ms;
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 89U * MS);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);

	/* Off by default; the limit for the whole reply can be set. */
	begin(&(const struct omnimodbus_client_settings){.whole_reply_ms = 901});
	sim.on_request = answer_with_gaps_of_90_ms;
	CHECK_INT(read_one(5), OMNIMODBUS_OK);
	omnimodbus_client_close(&client);
	begin(&(const struct omnimodbus_client_settings){.whole_reply_ms = 899,
							 .reply_gap_ms = 2000});
	sim.on_request = answer_with_gaps_of_90_ms;
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 899U * MS);
	omnimodbus_client_close(&client);
}

/* The program was busy elsewhere, and the reply came in time. */
static void a_reply_that_is_there_counts_also_after_the_limit(void)
{
	begin(NULL);
	sim.on_request = answer_after_500_ms;
	CHECK_INT(start_read(3), OMNIMODBUS_OK);
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	}
	sim.now_us += 9000U * MS;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_OK);
	CHECK_INT(value, 3);
	omnimodbus_client_close(&client);
}

static void a_step_never_waits_and_the_deadline_says_when_to_step(void)
{
	begin(NULL);
	CHECK(omnimodbus_client_deadline(&client) == OMNIMODBUS_NEVER);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(start_read(2), OMNIMODBUS_ERROR_BUSY);
	CHECK_INT(read_one(2), OMNIMODBUS_ERROR_BUSY);
	CHECK(omnimodbus_client_deadline(&client) <= sim.now_us);
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	}
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	CHECK(omnimodbus_client_deadline(&client) == sim.now_us + 1000U * MS);
	CHECK_INT(sim.events, OMNIMODBUS_WANT_RECEIVE);
	sim.now_us = omnimodbus_client_deadline(&client) - 1U;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim.now_us++;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK(omnimodbus_client_deadline(&client) == OMNIMODBUS_NEVER);
	CHECK_INT(sim.events, 0); /* an idle client ends no wait of the program */
	CHECK_INT(sim.waits, 0);
	omnimodbus_client_close(&client);
}

static void single_bytes_make_whole_messages(void)
{
	begin(NULL);
	sim.on_request = answer;
	sim.send_max = 1;
	sim.receive_max = 1;
	CHECK_INT(read_one(0x1234), OMNIMODBUS_OK);
	CHECK_INT(value, 0x1234);
	CHECK_INT(sim.sent_count, 12);
	omnimodbus_client_close(&client);
}

/* Late replies (TCP-4) */

/* Sends the open request and lets its time pass without a reply. *late is the reply to it. */
static size_t time_out_request(uint16_t address, uint8_t *late)
{
	size_t start = sim.sent_count;

	CHECK_INT(read_one(address), OMNIMODBUS_ERROR_TIMEOUT);
	return reply_to(late, &sim.sent[start]);
}

static void a_late_reply_before_the_next_request_is_dropped(void)
{
	uint8_t late[OMNIMODBUS_TCP_FRAME_MAX];
	size_t length;

	begin(NULL);
	length = time_out_request(0x11, late);
	sim_peer_sends(&sim, late, length, 0U, 0U);
	sim.on_request = answer;
	CHECK_INT(read_one(0x22), OMNIMODBUS_OK);
	CHECK_INT(value, 0x22);
	CHECK_INT(sim.closes, 0);
	omnimodbus_client_close(&client);
}

static uint8_t late_reply[OMNIMODBUS_TCP_FRAME_MAX];
static size_t late_length;

static void answer_after_the_late_reply(struct sim *peer, const uint8_t *frame, size_t length)
{
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];

	/* The first request has no answer. */
	if (peer->frames == 1U) {
		return;
	}
	(void)length;
	sim_peer_sends(peer, late_reply, late_length, 10U * MS, 0U);
	length = reply_to(reply, frame);
	sim_peer_sends(peer, reply, length, 20U * MS, 0U);
}

static void a_late_reply_after_the_next_request_is_dropped(void)
{
	begin(NULL);
	sim.on_request = answer_after_the_late_reply;
	late_length = time_out_request(0x11, late_reply);
	CHECK_INT(read_one(0x22), OMNIMODBUS_OK);
	CHECK_INT(value, 0x22);
	CHECK_INT(sim.closes, 0);
	omnimodbus_client_close(&client);
}

/* A part of the late reply is there before the next request goes out, the rest comes later. */
static void a_late_reply_in_two_parts_is_dropped(void)
{
	for (size_t first = 1U; first < 11U; first++) {
		uint8_t late[OMNIMODBUS_TCP_FRAME_MAX];
		size_t length;

		begin(NULL);
		length = time_out_request(0x11, late);
		CHECK_INT(length, 11);
		sim_peer_sends(&sim, late, first, 0U, 0U);
		sim_peer_sends(&sim, &late[first], length - first, 50U * MS, 0U);
		sim.on_request = answer_after_500_ms;
		CHECK_INT(read_one(0x22), OMNIMODBUS_OK);
		CHECK_INT(value, 0x22);
		CHECK_INT(sim.closes, 0);
		omnimodbus_client_close(&client);
	}
}

/* Old replies without an end must not hold the request. */
static void a_stream_of_late_replies_does_not_extend_the_limit(void)
{
	uint8_t late[OMNIMODBUS_TCP_FRAME_MAX];
	size_t length;

	begin(NULL);
	length = time_out_request(0x11, late);
	for (unsigned int i = 0U; i < 200U; i++) {
		sim_peer_sends(&sim, late, length, i * 10U * MS, 0U);
	}
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 1000U * MS);
	CHECK_INT(sim.frames, 2);
	omnimodbus_client_close(&client);
}

static void one_step_takes_at_most_one_message(void)
{
	uint8_t late[OMNIMODBUS_TCP_FRAME_MAX];
	size_t length;
	size_t taken;

	begin(NULL);
	length = time_out_request(0x11, late);
	for (unsigned int i = 0U; i < 5U; i++) {
		sim_peer_sends(&sim, late, length, 0U, 0U);
	}
	sim.on_request = answer_after_500_ms;
	CHECK_INT(start_read(0x22), OMNIMODBUS_OK);
	for (unsigned int i = 0U; i < 5U; i++) {
		taken = sim.taken;
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		CHECK_INT(sim.taken - taken, length);
		/* The next wait ends at once. */
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	CHECK_INT(sim.frames, 2);
	sim_wait(&sim, omnimodbus_client_deadline(&client));
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_OK);
	CHECK_INT(value, 0x22);
	omnimodbus_client_close(&client);
}

static uint16_t sent_transaction(size_t number)
{
	const uint8_t *frame = &sim.sent[number * 12U];

	return (uint16_t)(frame[0] << 8 | frame[1]);
}

static enum omnimodbus_result read_with_transaction(uint16_t transaction)
{
	enum omnimodbus_result result;
	const struct omnimodbus_request request = {.function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						   .quantity = 1,
						   .registers = &value,
						   .set_transaction = true,
						   .transaction = transaction};

	CHECK_INT(omnimodbus_client_start(&client, &request), OMNIMODBUS_OK);
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	return result;
}

/* MTG 4.4.1.2: the identifier ties the reply to its request. */
static void each_request_has_a_new_transaction_identifier(void)
{
	uint16_t next;

	begin(NULL);
	sim.on_request = answer;
	CHECK_INT(read_one(0), OMNIMODBUS_OK);
	CHECK_INT(read_one(0), OMNIMODBUS_OK);
	next = (uint16_t)(sent_transaction(1) + 1U);
	CHECK(sent_transaction(0) != sent_transaction(1));

	CHECK_INT(read_with_transaction(0xBEEF), OMNIMODBUS_OK);
	CHECK_INT(sent_transaction(2), 0xBEEF);
	CHECK_INT(read_one(0), OMNIMODBUS_OK);
	CHECK_INT(sent_transaction(3), next);

	omnimodbus_client_close(&client);
}

/* Closed connections (API-5) */

static const struct omnimodbus_client_settings reconnecting = {.reconnect = true};

static void the_first_request_reports_why_there_is_no_connection(void)
{
	sim_init(&sim);
	sim.script[0].result = OMNIMODBUS_ERROR_SYSTEM;
	client = (struct omnimodbus_client){0};
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(sim.opens, 1);
	omnimodbus_client_close(&client);

	/* The same when the connection fails while the request waits for it. */
	sim_init(&sim);
	sim.script[0] = (struct sim_open){OMNIMODBUS_ERROR_SYSTEM, 20U * MS};
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(sim.events, 0); /* so that opening it again ends no wait either */
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(sim.opens, 1);
	omnimodbus_client_close(&client);
}

static void a_server_that_closed_in_the_meantime_is_noticed_before_sending(void)
{
	begin(NULL);
	sim.on_request = answer;
	CHECK_INT(read_one(1), OMNIMODBUS_OK);
	sim.closed_us = sim.now_us;
	CHECK_INT(read_one(2), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(sim.closes, 1);
	CHECK_INT(read_one(2), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(sim.opens, 1);
	omnimodbus_client_close(&client);

	/* With "connect again" on, the request goes out once, on a new connection. */
	begin(&reconnecting);
	sim.on_request = answer;
	CHECK_INT(read_one(1), OMNIMODBUS_OK);
	sim.closed_us = sim.now_us;
	CHECK_INT(read_one(2), OMNIMODBUS_OK);
	CHECK_INT(value, 2);
	CHECK_INT(sim.frames, 2);
	CHECK_INT(sim.opens, 2);
	omnimodbus_client_close(&client);
}

static void a_server_that_stays_away_gets_one_try_for_each_request(void)
{
	begin(&reconnecting);
	sim.on_request = answer;
	CHECK_INT(read_one(1), OMNIMODBUS_OK);
	sim.closed_us = sim.now_us;
	for (unsigned int i = 1U; i < 5U; i++) {
		sim.script[i].result = OMNIMODBUS_ERROR_SYSTEM;
	}
	for (unsigned int i = 2U; i < 6U; i++) {
		CHECK_INT(read_one(2), OMNIMODBUS_ERROR_SYSTEM);
		CHECK_INT(sim.opens, i);
	}
	CHECK_INT(sim.frames, 1);
	/* It comes back. */
	CHECK_INT(read_one(2), OMNIMODBUS_OK);
	CHECK_INT(sim.opens, 6);
	omnimodbus_client_close(&client);

	/* A time limit ends each try, also the first. */
	sim_init(&sim);
	sim.script[0].delay_us = OMNIMODBUS_NEVER;
	sim.script[1].delay_us = OMNIMODBUS_NEVER;
	value = 0x7777U;
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport, &reconnecting), OMNIMODBUS_OK);
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 5000U * MS);
	CHECK_INT(sim.opens, 1);
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 5000U * MS);
	CHECK_INT(sim.opens, 2);
	omnimodbus_client_close(&client);
}

/* The program started before the server, and nobody has asked for the connection since. */
static void a_first_attempt_that_failed_earlier_does_not_fail_the_request(void)
{
	for (unsigned int i = 0U; i < 2U; i++) {
		sim_init(&sim);
		sim.script[0] = (struct sim_open){OMNIMODBUS_ERROR_SYSTEM, i * 20U * MS};
		sim.on_request = answer;
		client = (struct omnimodbus_client){0};
		CHECK_INT(omnimodbus_client_open(&client, &sim.transport, &reconnecting),
			  OMNIMODBUS_OK);
		sim.now_us += 60000U * MS;
		CHECK_INT(read_one(4), OMNIMODBUS_OK);
		CHECK_INT(value, 4);
		CHECK_INT(sim.opens, 2);
		omnimodbus_client_close(&client);
	}
}

/* A program closes the client in the middle of a request whose connection has just ended. The next
 * connection then comes up, and no request waits for it. */
static void a_closed_client_leaves_nothing_to_wait_for(void)
{
	begin(&reconnecting);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	sim.closed_us = sim.now_us;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	CHECK(!sim.connected);
	omnimodbus_client_close(&client);
	CHECK_INT(sim.events, 0);

	sim.script[1].delay_us = 400U * MS;
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport, NULL), OMNIMODBUS_OK);
	CHECK(sim.opening);
	CHECK_INT(sim.events, 0);
	omnimodbus_client_close(&client);
}

static void close_after_half_a_reply(struct sim *peer, const uint8_t *frame, size_t length)
{
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];

	(void)length;
	(void)reply_to(reply, frame);
	if (peer->opens == 1U) {
		sim_peer_sends(peer, reply, 8, 0U, 0U);
		peer->closed_us = peer->now_us + 5U * MS;
	} else {
		sim_peer_sends(peer, reply, 11, 0U, 0U);
	}
}

/* API-6: the server may have carried it out. */
static void a_request_whose_reply_was_lost_is_not_repeated(void)
{
	begin(&reconnecting);
	sim.on_request = close_after_half_a_reply;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(sim.opens, 1);
	/* No part of the old reply reaches the next one. */
	CHECK_INT(read_one(2), OMNIMODBUS_OK);
	CHECK_INT(value, 2);
	CHECK_INT(sim.frames, 2);
	omnimodbus_client_close(&client);
}

static void a_broken_header_closes_the_connection(void)
{
	static const uint8_t broken[] = {0x00, 0x01, 0x00, 0x07, 0x00, 0x05, 0xFF, 0x03, 0x02};
	static const uint8_t too_long[] = {0x00, 0x01, 0x00, 0x00, 0x01, 0x05, 0xFF, 0x03, 0x02};

	begin(NULL);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim_peer_sends(&sim, broken, sizeof(broken), 0U, 0U);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_PROTOCOL_ID);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);

	begin(NULL);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim_peer_sends(&sim, too_long, sizeof(too_long), 0U, 0U);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_LENGTH_FIELD);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);
}

static void an_error_of_the_system_is_reported(void)
{
	begin(NULL);
	sim.send_error = OMNIMODBUS_ERROR_SYSTEM;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);

	begin(NULL);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim.receive_error = OMNIMODBUS_ERROR_SYSTEM;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);

	/* Nothing was sent, so a new connection may take the request. */
	begin(&reconnecting);
	sim.on_request = answer;
	sim.send_error = OMNIMODBUS_ERROR_CLOSED;
	CHECK_INT(read_one(6), OMNIMODBUS_OK);
	CHECK_INT(value, 6);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(sim.opens, 2);
	omnimodbus_client_close(&client);
}

/* Retries (API-6) */

static void answer_the_third(struct sim *peer, const uint8_t *frame, size_t length)
{
	if (peer->frames >= 3U) {
		answer(peer, frame, length);
	}
}

static void a_request_is_repeated_as_often_as_the_caller_set(void)
{
	begin(&(const struct omnimodbus_client_settings){.retries = 2});
	sim.on_request = answer_the_third;
	CHECK_INT(read_one(7), OMNIMODBUS_OK);
	CHECK_INT(value, 7);
	CHECK_INT(sim.frames, 3);
	CHECK(sent_transaction(0) != sent_transaction(1));
	CHECK(sent_transaction(1) != sent_transaction(2));
	CHECK_BYTES(&sim.sent[2], &sim.sent[26], 10);
	omnimodbus_client_close(&client);

	begin(&(const struct omnimodbus_client_settings){.retries = 2, .reply_ms = 100});
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 300U * MS);
	CHECK_INT(sim.frames, 3);
	CHECK_INT(sim.closes, 0);
	/* Each request has the full number again. */
	CHECK_INT(time_until(OMNIMODBUS_ERROR_TIMEOUT), 300U * MS);
	CHECK_INT(sim.frames, 6);
	omnimodbus_client_close(&client);
}

static void answer_wrong_then_with_an_exception(struct sim *peer, const uint8_t *frame,
						size_t length)
{
	static const uint8_t pdus[] = {0x04, 0x00, 0x83, 0x06};
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];

	memcpy(&reply[OMNIMODBUS_TCP_HEADER_LENGTH], &pdus[peer->frames == 1U ? 0 : 2], 2);
	length = omnimodbus_tcp_frame_finish(reply, sizeof(reply),
					     (uint16_t)(frame[0] << 8 | frame[1]), frame[6], 2);
	sim_peer_sends(peer, reply, length, 0U, 0U);
}

static void a_wrong_reply_is_retried_and_an_exception_is_not(void)
{
	begin(&(const struct omnimodbus_client_settings){.retries = 5});
	sim.on_request = answer_wrong_then_with_an_exception;
	CHECK_INT(read_one(7), OMNIMODBUS_SERVER_DEVICE_BUSY);
	CHECK_INT(sim.frames, 2);
	omnimodbus_client_close(&client);
}

static void close_after_each_request(struct sim *peer, const uint8_t *frame, size_t length)
{
	(void)frame;
	(void)length;
	peer->closed_us = peer->now_us;
}

static void a_retry_needs_a_connection_and_a_request_connects_once(void)
{
	begin(&(const struct omnimodbus_client_settings){.retries = 5});
	sim.on_request = close_after_each_request;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(sim.opens, 1);
	omnimodbus_client_close(&client);

	begin(&(const struct omnimodbus_client_settings){.retries = 5, .reconnect = true});
	sim.on_request = close_after_each_request;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(sim.frames, 2);
	CHECK_INT(sim.opens, 2);
	omnimodbus_client_close(&client);
}

/* Chosen identifiers and late steps (TCP-4) */

/* The automatic identifiers may meet a chosen one again, so no late reply to it may arrive. */
static void a_chosen_identifier_without_a_reply_ends_the_connection(void)
{
	uint16_t first;

	begin(&(const struct omnimodbus_client_settings){.reconnect = true});
	sim.on_request = answer;
	CHECK_INT(read_one(0), OMNIMODBUS_OK);
	first = (uint16_t)(sent_transaction(0) + 1U);
	sim.on_request = NULL;
	CHECK_INT(read_with_transaction(first), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.closes, 1);
	CHECK_INT(read_with_transaction((uint16_t)(first + 1U)), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.closes, 2);

	/* The next automatic one equals the first chosen one, on a connection of its own. */
	sim.on_request = answer;
	CHECK_INT(read_one(0x22), OMNIMODBUS_OK);
	CHECK_INT(sent_transaction(3), first);
	CHECK_INT(value, 0x22);
	CHECK_INT(sim.opens, 3);
	omnimodbus_client_close(&client);

	/* Without "connect again", the next request finds no connection. */
	begin(NULL);
	CHECK_INT(read_with_transaction(9), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	omnimodbus_client_close(&client);
}

static void a_repeated_request_never_has_the_chosen_identifier_again(void)
{
	/* After a time-out, on a new connection. */
	begin(&(const struct omnimodbus_client_settings){.retries = 1, .reconnect = true});
	CHECK_INT(read_with_transaction(0xBEEF), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.frames, 2);
	CHECK_INT(sim.opens, 2);
	CHECK_INT(sent_transaction(0), 0xBEEF);
	CHECK(sent_transaction(1) != 0xBEEF);
	omnimodbus_client_close(&client);

	/* After a wrong reply, on the same one. */
	begin(&(const struct omnimodbus_client_settings){.retries = 1});
	sim.on_request = answer_wrong_then_with_an_exception;
	CHECK_INT(read_with_transaction(0xBEEF), OMNIMODBUS_SERVER_DEVICE_BUSY);
	CHECK_INT(sim.frames, 2);
	CHECK_INT(sim.opens, 1);
	CHECK(sent_transaction(1) != 0xBEEF);
	omnimodbus_client_close(&client);

	/* Also when the chosen one is the next automatic one. */
	begin(&(const struct omnimodbus_client_settings){.retries = 1});
	sim.on_request = answer;
	CHECK_INT(read_one(0), OMNIMODBUS_OK);
	sim.on_request = answer_wrong_then_with_an_exception;
	sim.frames = 0U;
	CHECK_INT(read_with_transaction((uint16_t)(sent_transaction(0) + 1U)),
		  OMNIMODBUS_SERVER_DEVICE_BUSY);
	CHECK(sent_transaction(2) != sent_transaction(1));
	omnimodbus_client_close(&client);

	/* A request that was never sent is not repeated: it keeps its identifier. */
	begin(&reconnecting);
	sim.on_request = answer;
	sim.closed_us = sim.now_us;
	CHECK_INT(read_with_transaction(0xBEEF), OMNIMODBUS_OK);
	CHECK_INT(sim.opens, 2);
	CHECK_INT(sent_transaction(0), 0xBEEF);
	omnimodbus_client_close(&client);
}

/* The program steps late, and the late reply to an earlier request waits before the right one. */
static void a_late_step_reads_past_a_late_reply(void)
{
	static const uint8_t late[] = {0x77, 0x77, 0, 0, 0, 5, 0xFF, 0x03, 0x02, 0x11, 0x11};
	uint8_t reply[OMNIMODBUS_TCP_FRAME_MAX];

	/* The retry must not happen: it could write twice. */
	begin(&(const struct omnimodbus_client_settings){.retries = 1});
	CHECK_INT(start_read(0x22), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim_peer_sends(&sim, late, sizeof(late), 10U * MS, 0U);
	sim_peer_sends(&sim, late, sizeof(late), 10U * MS, 0U);
	sim_peer_sends(&sim, reply, reply_to(reply, sim.sent), 20U * MS, 0U);
	sim.now_us += 9000U * MS;
	for (unsigned int i = 0U; i < 2U; i++) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		CHECK(omnimodbus_client_deadline(&client) <= sim.now_us);
	}
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_OK);
	CHECK_INT(value, 0x22);
	CHECK_INT(sim.frames, 1);
	omnimodbus_client_close(&client);
}

/* Late replies that come faster than the steps end the request, too. */
static void late_replies_without_a_pause_end_the_request(void)
{
	uint8_t late[OMNIMODBUS_TCP_FRAME_MAX];
	enum omnimodbus_result result = OMNIMODBUS_PENDING;
	uint64_t start;
	size_t length;

	begin(NULL);
	length = time_out_request(0x11, late);
	CHECK_INT(start_read(0x22), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	start = sim.now_us;
	for (unsigned int i = 0U; i < 700U && result == OMNIMODBUS_PENDING; i++) {
		sim_peer_sends(&sim, late, length, 0U, 0U);
		result = omnimodbus_client_step(&client);
		sim.now_us += 10U * MS;
	}
	CHECK_INT(result, OMNIMODBUS_ERROR_TIMEOUT);
	/* The first byte in 1 s, then no more than the time of one whole reply. */
	CHECK(sim.now_us - start <= 6100U * MS);
	omnimodbus_client_close(&client);
}

/* A message that begins at the end of that time gets no more of it, and the next request has all of
 * its own time again. */
static void the_time_for_late_replies_is_that_of_one_reply(void)
{
	uint8_t late[OMNIMODBUS_TCP_FRAME_MAX];
	uint64_t end;
	size_t length;

	begin(&reconnecting);
	length = time_out_request(0x11, late);
	CHECK_INT(start_read(0x22), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim.now_us += 2000U * MS;
	end = sim.now_us + 5000U * MS;
	for (unsigned int i = 0U; i < 490U; i++) {
		sim_peer_sends(&sim, late, length, 0U, 0U);
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim.now_us += 10U * MS;
	}
	sim_peer_sends(&sim, late, 4U, 0U, 0U);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	CHECK_INT(omnimodbus_client_deadline(&client), end);
	sim.now_us = end;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.closes, 1);

	CHECK_INT(start_read(0x33), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim_peer_sends(&sim, late, 4U, 0U, 0U);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	CHECK_INT(omnimodbus_client_deadline(&client), sim.now_us + 5000U * MS);
	omnimodbus_client_close(&client);
}

/* Trace (API-8) */

struct trace {
	unsigned int count;
	struct omnimodbus_trace_event events[8];
	uint8_t data[8][OMNIMODBUS_TCP_FRAME_MAX];
};
static struct trace trace;

static void record(void *context, const struct omnimodbus_trace_event *event)
{
	struct trace *to = context;

	CHECK(to->count < 8U && event->length > 0U && event->length <= OMNIMODBUS_TCP_FRAME_MAX);
	to->events[to->count] = *event;
	memcpy(to->data[to->count], event->data, event->length);
	to->count++;
}

static const struct omnimodbus_client_settings traced = {.trace = record, .trace_context = &trace};

static void check_event(unsigned int number, bool sent, enum omnimodbus_result result,
			uint64_t time_us, const uint8_t *data, size_t length)
{
	const struct omnimodbus_trace_event *event = &trace.events[number];

	CHECK(number < trace.count);
	CHECK_INT(event->sent, sent);
	CHECK_INT(event->result, result);
	CHECK_INT(event->time_us, time_us);
	CHECK_INT(event->channel, 0);
	CHECK_INT(event->length, length);
	CHECK_BYTES(trace.data[number], data, length);
}

static void the_trace_gets_each_frame_once(void)
{
	uint8_t late[OMNIMODBUS_TCP_FRAME_MAX];
	uint64_t start;
	size_t length;

	memset(&trace, 0, sizeof(trace));
	begin(&traced);
	sim.send_max = 5;
	start = sim.now_us;
	length = time_out_request(0x11, late);
	CHECK_INT(trace.count, 1);
	check_event(0, true, OMNIMODBUS_OK, start, sim.sent, 12);

	sim_peer_sends(&sim, late, length, 0U, 0U);
	sim.on_request = answer_after_500_ms;
	start = sim.now_us;
	CHECK_INT(read_one(0x22), OMNIMODBUS_OK);
	CHECK_INT(trace.count, 4);
	check_event(1, false, OMNIMODBUS_ERROR_TIMEOUT, start, late, length); /* no open request */
	check_event(2, true, OMNIMODBUS_OK, start, &sim.sent[12], 12);
	length = reply_to(late, &sim.sent[12]);
	check_event(3, false, OMNIMODBUS_OK, start + 500U * MS, late, length);
	omnimodbus_client_close(&client);
}

static void the_trace_says_why_bytes_were_dropped(void)
{
	static const uint8_t broken[] = {0x00, 0x01, 0x00, 0x07, 0x00, 0x05};

	/* A connection that closes inside a reply. */
	memset(&trace, 0, sizeof(trace));
	begin(&traced);
	sim.on_request = close_after_half_a_reply;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(trace.count, 2);
	check_event(1, false, OMNIMODBUS_ERROR_CLOSED, sim.now_us, sim.bytes, 8);
	omnimodbus_client_close(&client);

	/* A header that is no Modbus header. */
	memset(&trace, 0, sizeof(trace));
	begin(&traced);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim_peer_sends(&sim, broken, sizeof(broken), 0U, 0U);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_PROTOCOL_ID);
	CHECK_INT(trace.count, 2);
	check_event(1, false, OMNIMODBUS_ERROR_PROTOCOL_ID, sim.now_us, broken, sizeof(broken));
	omnimodbus_client_close(&client);

	/* A wrong reply. An exception is a good frame. */
	memset(&trace, 0, sizeof(trace));
	begin(&(const struct omnimodbus_client_settings){
		.trace = record, .trace_context = &trace, .retries = 1});
	sim.on_request = answer_wrong_then_with_an_exception;
	CHECK_INT(read_one(1), OMNIMODBUS_SERVER_DEVICE_BUSY);
	CHECK_INT(trace.count, 4);
	check_event(1, false, OMNIMODBUS_ERROR_FUNCTION_MISMATCH, sim.now_us, sim.bytes, 9);
	check_event(3, false, OMNIMODBUS_OK, sim.now_us, &sim.bytes[9], 9);
	omnimodbus_client_close(&client);
	CHECK_INT(trace.count, 4);
}

/* Checks */

static void the_client_fits_into_one_kibibyte(void)
{
	/* QUA-6, on a 64-bit host; a 32-bit target needs less. */
	CHECK(sizeof(struct omnimodbus_client) <= 768U);
}

int main(void)
{
	RUN(single_bytes_make_whole_messages);
	RUN(a_step_never_waits_and_the_deadline_says_when_to_step);
	RUN(a_reply_that_is_there_counts_also_after_the_limit);
	RUN(a_request_that_is_sent_in_part_closes_the_connection);
	RUN(the_first_request_waits_for_the_connection);
	RUN(a_silent_peer_ends_the_request_and_keeps_the_connection);
	RUN(a_connection_that_does_not_come_ends_the_request);
	RUN(a_peer_that_takes_nothing_ends_the_request);
	RUN(bytes_one_by_one_do_not_extend_the_limit);
	RUN(the_gap_limit_counts_from_byte_to_byte);
	RUN(a_late_reply_before_the_next_request_is_dropped);
	RUN(a_late_reply_after_the_next_request_is_dropped);
	RUN(a_late_reply_in_two_parts_is_dropped);
	RUN(a_stream_of_late_replies_does_not_extend_the_limit);
	RUN(one_step_takes_at_most_one_message);
	RUN(each_request_has_a_new_transaction_identifier);
	RUN(the_first_request_reports_why_there_is_no_connection);
	RUN(a_server_that_closed_in_the_meantime_is_noticed_before_sending);
	RUN(a_server_that_stays_away_gets_one_try_for_each_request);
	RUN(a_first_attempt_that_failed_earlier_does_not_fail_the_request);
	RUN(a_closed_client_leaves_nothing_to_wait_for);
	RUN(a_request_whose_reply_was_lost_is_not_repeated);
	RUN(a_broken_header_closes_the_connection);
	RUN(an_error_of_the_system_is_reported);
	RUN(a_request_is_repeated_as_often_as_the_caller_set);
	RUN(a_wrong_reply_is_retried_and_an_exception_is_not);
	RUN(a_retry_needs_a_connection_and_a_request_connects_once);
	RUN(the_trace_gets_each_frame_once);
	RUN(the_trace_says_why_bytes_were_dropped);
	RUN(a_chosen_identifier_without_a_reply_ends_the_connection);
	RUN(a_repeated_request_never_has_the_chosen_identifier_again);
	RUN(a_late_step_reads_past_a_late_reply);
	RUN(late_replies_without_a_pause_end_the_request);
	RUN(the_time_for_late_replies_is_that_of_one_reply);
	RUN(the_client_fits_into_one_kibibyte);
	return check_result();
}
