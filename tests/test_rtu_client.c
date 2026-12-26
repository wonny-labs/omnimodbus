/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The client as the master of a simulated serial line: silence, broadcast, damaged replies, frames
 * of other units, echo, trace. The clock is simulated, so each time is exact. "MSL" is "MODBUS over
 * Serial Line Specification and Implementation Guide V1.02".
 */
#include "check.h"
#include "fake_server.h"
#include "sim_transport.h"
#include <omnimodbus/client.h>
#include <omnimodbus/rtu_frame.h>

#define MS        1000U
#define UNIT      17U
#define CHARACTER 1146U
#define SILENCE   4011U
#define PIECE_GAP 20000U
/* A request with one address and one quantity or value. */
#define REQUEST   8U

static struct sim sim;
static struct omnimodbus_client client;
static struct fake_server server;
static uint16_t value;

/* What the slave sends as its next reply; answer() changes it back after each request. */
static uint64_t reply_delay_us; /* after the last stop bit of the request */
static uint64_t reply_gap_us;   /* from byte to byte */
static size_t reply_cut;        /* leaves out so many bytes at the end */
static size_t flipped_byte;     /* counted from 1; 0: none */

/* The time from now to the end of the request that is on the line. */
static uint64_t until_line_is_free(void)
{
	return sim.line_free_us > sim.now_us ? sim.line_free_us - sim.now_us : 0U;
}

static void slave_sends(uint8_t unit, const uint8_t *pdu, size_t length)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];

	memcpy(&frame[1], pdu, length);
	length = omnimodbus_rtu_frame_finish(frame, sizeof(frame), unit, UINT8_MAX, length) -
		 reply_cut;
	if (flipped_byte != 0U) {
		frame[flipped_byte - 1U] ^= 0x01U;
	}
	sim_peer_sends(&sim, frame, length, until_line_is_free() + reply_delay_us, reply_gap_us);
	reply_delay_us = 3U * MS;
	reply_gap_us = CHARACTER;
	reply_cut = 0U;
	flipped_byte = 0U;
}

/* A slave that answers as the specification says, with the data of server. */
static void answer(struct sim *peer, const uint8_t *frame, size_t length)
{
	const struct omnimodbus_access access = {.context = &server, .unit = frame[0]};
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	const uint8_t *pdu;
	size_t pdu_length;

	(void)peer;
	CHECK_INT(omnimodbus_rtu_reply_check(frame, length, frame[0], &pdu, &pdu_length),
		  frame[0] == 0U ? OMNIMODBUS_ERROR_UNIT_MISMATCH : OMNIMODBUS_OK);
	length = omnimodbus_server_reply(&fake_callbacks, &access, &frame[1], length - 3U, reply,
					 sizeof(reply));
	if (frame[0] != OMNIMODBUS_RTU_BROADCAST) {
		slave_sends(frame[0], reply, length);
	}
}

static void start(const struct omnimodbus_client_settings *settings)
{
	client = (struct omnimodbus_client){0};
	value = 0x7777U;
	reply_delay_us = 3U * MS;
	reply_gap_us = CHARACTER;
	reply_cut = 0U;
	flipped_byte = 0U;
	for (unsigned int i = 0U; i < 1000U; i++) {
		server.registers[0][i] = (uint16_t)(0x1000U + i);
	}
	CHECK_INT(omnimodbus_client_open(&client, &sim.transport, settings), OMNIMODBUS_OK);
}

/* Opens the client on a fresh line with a slave; set up more in sim before the first request. */
static void begin(const struct omnimodbus_client_settings *settings)
{
	sim_init_line(&sim);
	sim.on_request = answer;
	start(settings);
}

static enum omnimodbus_result read_one(uint16_t address)
{
	return omnimodbus_read_holding_registers(&client, UNIT, address, 1, &value);
}

static enum omnimodbus_result start_read(uint16_t address)
{
	const struct omnimodbus_request request = {.unit = UNIT,
						   .function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						   .address = address,
						   .quantity = 1,
						   .registers = &value};

	return omnimodbus_client_start(&client, &request);
}

static void a_good_request_follows(void)
{
	CHECK_INT(read_one(55), OMNIMODBUS_OK);
	CHECK_INT(value, 0x1037);
}

/* Requests and replies */

static void a_request_is_an_rtu_frame(void)
{
	uint8_t expected[REQUEST] = {0, 0x03, 0x02, 0x10, 0x00, 0x02};
	uint16_t values[3] = {0, 0, 0x7777};

	CHECK_INT(omnimodbus_rtu_frame_finish(expected, sizeof(expected), UNIT, 247U, 5U), REQUEST);
	begin(NULL);
	CHECK_INT(omnimodbus_read_holding_registers(&client, UNIT, 0x210, 2, values),
		  OMNIMODBUS_OK);
	CHECK_INT(values[0], 0x1210);
	CHECK_INT(values[1], 0x1211);
	CHECK_INT(values[2], 0x7777);
	CHECK_INT(sim.sent_count, REQUEST);
	CHECK_BYTES(sim.sent, expected, REQUEST);
	omnimodbus_client_close(&client);
}

static void every_call_works(void)
{
	static const uint16_t written[OMNIMODBUS_WRITE_REGISTERS_MAX] = {0xF00D, 0xBEEF};
	static uint16_t registers[OMNIMODBUS_READ_REGISTERS_MAX];
	static uint8_t bits[OMNIMODBUS_BITS_TO_BYTES(OMNIMODBUS_READ_BITS_MAX)];
	const uint8_t id[] = {0x21, 0xFF, 0x07};
	uint8_t data[OMNIMODBUS_PDU_MAX];
	size_t length = 0U;

	begin(NULL);
	server.server_id = id;
	server.server_id_length = sizeof(id);
	server.bits[OMNIMODBUS_DISCRETE_INPUTS][301] = 1U;
	server.registers[1][7] = 0xABCD;
	CHECK_INT(omnimodbus_read_coils(&client, UNIT, 0, OMNIMODBUS_READ_BITS_MAX, bits),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_discrete_inputs(&client, UNIT, 300, 9, bits), OMNIMODBUS_OK);
	CHECK_INT(bits[0], 0x02);
	CHECK_INT(omnimodbus_read_holding_registers(&client, UNIT, 0, OMNIMODBUS_READ_REGISTERS_MAX,
						    registers),
		  OMNIMODBUS_OK);
	CHECK_INT(registers[OMNIMODBUS_READ_REGISTERS_MAX - 1U], 0x107C);
	CHECK_INT(omnimodbus_read_input_registers(&client, UNIT, 7, 1, &value), OMNIMODBUS_OK);
	CHECK_INT(value, 0xABCD);
	CHECK_INT(omnimodbus_write_coil(&client, UNIT, 40, true), OMNIMODBUS_OK);
	CHECK_INT(server.bits[OMNIMODBUS_COILS][40], 1);
	CHECK_INT(omnimodbus_write_register(&client, UNIT, 41, 0x4321), OMNIMODBUS_OK);
	CHECK_INT(server.registers[0][41], 0x4321);
	bits[0] = 0x05;
	CHECK_INT(omnimodbus_write_coils(&client, UNIT, 50, 3, bits), OMNIMODBUS_OK);
	CHECK_INT(server.bits[OMNIMODBUS_COILS][52], 1);
	CHECK_INT(omnimodbus_write_registers(&client, UNIT, 60, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     written),
		  OMNIMODBUS_OK);
	CHECK_INT(server.registers[0][61], 0xBEEF);
	CHECK_INT(omnimodbus_report_server_id(&client, UNIT, data, sizeof(data), &length),
		  OMNIMODBUS_OK);
	CHECK_INT(length, sizeof(id));
	CHECK_BYTES(data, id, sizeof(id));
	CHECK_INT(omnimodbus_mask_write_register(&client, UNIT, 41, 0xFF00, 0x0011), OMNIMODBUS_OK);
	CHECK_INT(server.registers[0][41], 0x4311);
	CHECK_INT(omnimodbus_write_read_registers(&client, UNIT, 70, 2, written, 69, 3, registers),
		  OMNIMODBUS_OK);
	CHECK_INT(registers[2], 0xBEEF);
	CHECK_INT(sim.frames, 11);
	CHECK_INT(sim.closes, 0);
	omnimodbus_client_close(&client);
}

static void an_exception_is_the_result(void)
{
	begin(NULL);
	server.reads = 0U;
	server.writes = 0U;
	server.failing_call = 1U;
	server.failing_result = OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	CHECK_INT(read_one(1), OMNIMODBUS_ILLEGAL_DATA_ADDRESS);
	CHECK_INT(value, 0x7777);
	server.failing_call = 0U;
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

/* MSL 2.2: the units 248 to 255 are reserved. MSL 2.1: a broadcast has no reply, so only a write
 * makes sense. */
static void a_wrong_unit_sends_nothing(void)
{
	const uint8_t raw[] = {0x41, 0x01};
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t length;

	begin(NULL);
	CHECK_INT(omnimodbus_read_holding_registers(&client, 248, 0, 1, &value),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_write_register(&client, 255, 0, 1), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_read_holding_registers(&client, 0, 0, 1, &value),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_mask_write_register(&client, 0, 0, 1, 1), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_raw_request(&client, 0, raw, sizeof(raw), reply, sizeof(reply),
					 &length),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_read_holding_registers(&client, 247, 3, 1, &value), OMNIMODBUS_OK);
	CHECK_INT(sim.frames, 1);
	omnimodbus_client_close(&client);
}

/* API-9: some devices use the reserved units all the same. */
static void the_reserved_units_need_a_setting(void)
{
	begin(&(const struct omnimodbus_client_settings){.unit_max = 255U});
	CHECK_INT(omnimodbus_read_holding_registers(&client, 248, 3, 1, &value), OMNIMODBUS_OK);
	CHECK_INT(value, 0x1003);
	CHECK_INT(omnimodbus_write_register(&client, 255, 4, 9), OMNIMODBUS_OK);
	CHECK_INT(server.registers[0][4], 9);
	CHECK_INT(sim.sent[REQUEST], 255);
	omnimodbus_client_close(&client);

	begin(&(const struct omnimodbus_client_settings){.unit_max = 248U});
	CHECK_INT(omnimodbus_read_holding_registers(&client, 248, 3, 1, &value), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_holding_registers(&client, 249, 3, 1, &value),
		  OMNIMODBUS_ERROR_ARGUMENT);
	omnimodbus_client_close(&client);
}

static void send_unknown_code(struct sim *peer, const uint8_t *frame, size_t length)
{
	const uint8_t pdu[] = {0x41, 0x0A, 0x0B, 0x0C};

	(void)peer;
	(void)length;
	slave_sends(frame[0], pdu, sizeof(pdu));
}

/* Nobody knows the length of such a reply, so a pause ends it. */
static void a_raw_reply_of_unknown_length_ends_at_a_pause(void)
{
	const uint8_t raw[] = {0x41, 0x01};
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t length = 0U;
	uint64_t last_byte_us;

	begin(NULL);
	sim.on_request = send_unknown_code;
	CHECK_INT(omnimodbus_raw_request(&client, UNIT, raw, sizeof(raw), reply, sizeof(reply),
					 &length),
		  OMNIMODBUS_OK);
	last_byte_us = sim.times[sim.count - 1U];
	CHECK_INT(sim.now_us - last_byte_us, PIECE_GAP);
	CHECK_INT(length, 4);
	CHECK_BYTES(reply, ((const uint8_t[]){0x41, 0x0A, 0x0B, 0x0C}), 4);

	flipped_byte = 4U;
	CHECK_INT(omnimodbus_raw_request(&client, UNIT, raw, sizeof(raw), reply, sizeof(reply),
					 &length),
		  OMNIMODBUS_ERROR_CHECKSUM);
	omnimodbus_client_close(&client);
}

/* Silence before a request (MSL 2.5.1.1) */

static void the_line_is_silent_before_each_request(void)
{
	uint64_t opened_us;
	uint64_t last_byte_us;

	begin(NULL);
	opened_us = sim.now_us;
	a_good_request_follows();
	CHECK_INT(sim.frame_us - opened_us, SILENCE);
	last_byte_us = sim.times[sim.count - 1U];
	/* The result does not wait for the silence, but the next request does. */
	CHECK_INT(sim.now_us, last_byte_us);
	a_good_request_follows();
	CHECK_INT(sim.frame_us - last_byte_us, SILENCE);
	/* After a long rest, a request goes out at once. */
	sim.now_us += 50U * MS;
	last_byte_us = sim.now_us;
	a_good_request_follows();
	CHECK_INT(sim.frame_us, last_byte_us);
	omnimodbus_client_close(&client);
}

/* Such as a reply that came too late: its next piece may still be on its way. */
static void bytes_before_a_request_are_dropped(void)
{
	const uint8_t late[] = {UNIT, 0x03, 0x02, 0xBA, 0xAD};
	uint64_t start_us;

	begin(NULL);
	a_good_request_follows();
	sim.now_us += 100U * MS;
	start_us = sim.now_us;
	sim_peer_sends(&sim, late, 3U, 0U, 0U);
	sim_peer_sends(&sim, &late[3], 2U, 16U * MS, 0U);
	a_good_request_follows();
	CHECK_INT(sim.frame_us - start_us, 16U * MS + PIECE_GAP);
	/* The request after that waits as usual. */
	start_us = sim.now_us;
	a_good_request_follows();
	CHECK_INT(sim.frame_us - start_us, SILENCE);
	omnimodbus_client_close(&client);
}

/* A transport that knows when the bytes came: the line has been silent for long, but more than one
 * receive() is needed. */
static void all_old_bytes_are_dropped_before_a_request(void)
{
	static const uint8_t old[700] = {0};
	uint64_t start_us;

	begin(NULL);
	sim.transport.knows_arrival = true;
	sim_peer_sends(&sim, old, sizeof(old), 0U, 0U);
	sim.now_us += 500U * MS;
	start_us = sim.now_us;
	a_good_request_follows();
	CHECK_INT(sim.frame_us, start_us);
	omnimodbus_client_close(&client);
}

static void a_line_that_is_never_silent_ends_the_request(void)
{
	static const uint8_t noise[4000] = {0};
	uint64_t start_us;

	begin(NULL);
	start_us = sim.now_us;
	sim_peer_sends(&sim, noise, sizeof(noise), 0U, CHARACTER);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK(sim.now_us - start_us >= 1000U * MS && sim.now_us - start_us < 1020U * MS);
	CHECK_INT(sim.frames, 0);
	CHECK_INT(sim.closes, 0);
	omnimodbus_client_close(&client);
}

/* No byte is sent after the limit, although the line would be silent soon. */
static void a_line_that_is_silent_too_late_ends_the_request(void)
{
	static const uint8_t noise[12] = {0};
	uint64_t start_us;

	begin(&(const struct omnimodbus_client_settings){.reply_ms = 100});
	start_us = sim.now_us;
	sim_peer_sends(&sim, noise, sizeof(noise), 0U, 9U * MS);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.now_us - start_us, 100U * MS);
	CHECK_INT(sim.frames, 0);
	CHECK_INT(sim.closes, 0);
	a_good_request_follows();
	CHECK_INT(sim.frame_us - start_us, 99U * MS + PIECE_GAP);
	omnimodbus_client_close(&client);

	/* The same when the program itself was busy for longer. */
	begin(&(const struct omnimodbus_client_settings){.reply_ms = 100});
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim.now_us += 101U * MS;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.frames, 0);
	omnimodbus_client_close(&client);
}

/* Otherwise no request could ever be sent. */
static void a_time_for_the_reply_shorter_than_the_silence_works(void)
{
	begin(&(const struct omnimodbus_client_settings){.reply_ms = 1});
	reply_delay_us = 0U;
	a_good_request_follows();
	reply_delay_us = 0U;
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

/* Sending */

/* What comes while the request still leaves is no reply to it. Here it is the echo of a line for
 * which local_echo is not set, and the echo of code 6 equals its reply. */
static void bytes_that_come_while_sending_are_no_reply(void)
{
	begin(NULL);
	sim.echoes = true;
	sim.on_request = NULL;
	CHECK(omnimodbus_write_register(&client, UNIT, 90, 1) != OMNIMODBUS_OK);
	omnimodbus_client_close(&client);

	/* A late reply to an earlier request, and then the right one. */
	begin(NULL);
	sim_peer_sends(&sim, (const uint8_t[]){UNIT, 0x03, 0x02}, 3U, SILENCE + CHARACTER, CHARACTER);
	a_good_request_follows();
	CHECK_INT(sim.frames, 1);
	omnimodbus_client_close(&client);
}

/* More than one receive() takes, and a program that steps only twice. */
static void one_step_drops_all_bytes_that_came_too_early(void)
{
	static const uint8_t early[30] = {UNIT, 0x03, 0x02};

	begin(NULL);
	CHECK_INT(start_read(55), OMNIMODBUS_OK);
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	sim_peer_sends(&sim, early, sizeof(early), 0U, 0U);
	/* They came before the reply, which the slave has added already. */
	memmove(&sim.bytes[sizeof(early)], sim.bytes, sim.count - sizeof(early));
	memmove(&sim.times[sizeof(early)], sim.times,
		(sim.count - sizeof(early)) * sizeof(sim.times[0]));
	memcpy(sim.bytes, early, sizeof(early));
	for (size_t i = 0U; i < sizeof(early); i++) {
		sim.times[i] = sim.frame_us;
	}
	sim.now_us = sim.frame_us + 1U;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim.now_us += 500U * MS;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_OK);
	CHECK_INT(value, 0x1037);
	omnimodbus_client_close(&client);
}

/* A step does a limited amount of work (QUA-1), however much waits. */
static void one_step_drops_a_limited_number_of_bytes(void)
{
	static const uint8_t noise[4000] = {0};
	size_t taken;

	begin(NULL);
	sim.on_request = NULL;
	CHECK_INT(start_read(55), OMNIMODBUS_OK);
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	taken = sim.taken;
	sim.now_us = sim.frame_us + 1U;
	sim_peer_sends(&sim, noise, sizeof(noise), 0U, 0U);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	/* The longest frame, but not all. */
	CHECK(sim.taken - taken >= OMNIMODBUS_RTU_FRAME_MAX);
	CHECK(sim.taken - taken <= 2U * OMNIMODBUS_RTU_FRAME_MAX);
	omnimodbus_client_close(&client);
}

static void a_port_that_fails_while_the_request_leaves_is_closed(void)
{
	begin(NULL);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	sim.now_us = sim.frame_us + 1U;
	sim.receive_error = OMNIMODBUS_ERROR_SYSTEM;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);
}

static void the_time_for_the_reply_starts_after_the_last_stop_bit(void)
{
	begin(&(const struct omnimodbus_client_settings){.reply_ms = 200});
	sim.on_request = NULL;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.now_us - sim.frame_us, REQUEST * CHARACTER + 200U * MS);
	/* Only the reply is missing, so the port stays open. */
	CHECK_INT(sim.closes, 0);
	/* It waited, and did not ask without a pause. */
	CHECK(sim.waits < 10U);
	sim.on_request = answer;
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

static void a_driver_that_needs_longer_to_send_is_asked_again(void)
{
	begin(&(const struct omnimodbus_client_settings){.reply_ms = 200});
	sim.sent_late_us = 7300U;
	sim.on_request = NULL;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	/* Asked once in each millisecond. */
	CHECK_INT(sim.now_us - sim.frame_us, REQUEST * CHARACTER + 8U * MS + 200U * MS);
	/* No slave answers before the request has left. */
	reply_delay_us = 10U * MS;
	sim.on_request = answer;
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

/* The request might still go out at any time, so the port is closed, which discards it. */
static void a_request_that_does_not_leave_closes_the_port(void)
{
	begin(&(const struct omnimodbus_client_settings){.reply_ms = 200});
	sim.line_free_us = OMNIMODBUS_NEVER;
	sim.on_request = NULL;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.now_us - sim.frame_us, REQUEST * CHARACTER + 200U * MS);
	CHECK_INT(sim.closes, 1);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	omnimodbus_client_close(&client);

	begin(NULL);
	sim.send_free_us = OMNIMODBUS_NEVER;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.closes, 1);
	omnimodbus_client_close(&client);
}

/* At a low baud rate, a long request takes longer than the time for a reply. */
static void a_request_that_leaves_slowly_is_no_error(void)
{
	static const uint16_t registers[OMNIMODBUS_WRITE_REGISTERS_MAX] = {0};

	begin(&(const struct omnimodbus_client_settings){.reply_ms = 50});
	sim.send_max = 1U;
	sim.small_buffer = true;
	CHECK_INT(omnimodbus_write_registers(&client, UNIT, 0, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     registers),
		  OMNIMODBUS_OK);
	sim.send_max = SIM_BYTES;
	sim.small_buffer = false;
	CHECK_INT(omnimodbus_write_registers(&client, UNIT, 0, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     registers),
		  OMNIMODBUS_OK);
	CHECK_INT(sim.frames, 2);
	omnimodbus_client_close(&client);
}

/* The end of a reply */

/* A USB adapter holds bytes back for up to 16 ms (SER-3 says this for a slave). */
static void a_reply_may_come_in_pieces(void)
{
	begin(NULL);
	reply_gap_us = PIECE_GAP - 1U;
	a_good_request_follows();
	sim.receive_max = 1U;
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

static void a_pause_inside_a_reply_ends_it(void)
{
	begin(NULL);
	for (size_t cut = 1U; cut <= 6U; cut++) {
		uint64_t last_byte_us;

		reply_cut = cut;
		CHECK_INT(read_one(1), OMNIMODBUS_ERROR_MALFORMED);
		last_byte_us = sim.times[sim.count - 1U];
		CHECK_INT(sim.now_us - last_byte_us, PIECE_GAP);
	}
	CHECK_INT(value, 0x7777);
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

/* The time limit is for the first byte. */
static void a_reply_that_began_in_time_may_end_later(void)
{
	begin(&(const struct omnimodbus_client_settings){.reply_ms = 100});
	reply_delay_us = 99U * MS;
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

/* The program does something else for a long time, and the reply waits in the system. */
static void a_reply_that_is_there_counts_also_after_the_limit(void)
{
	begin(NULL);
	CHECK_INT(start_read(55), OMNIMODBUS_OK);
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	while (!sim_sent(&sim, 0U)) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	sim.now_us += 60000U * MS;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_OK);
	CHECK_INT(value, 0x1037);
	omnimodbus_client_close(&client);
}

/* After a damaged reply (SER-8) */

/* The request that failed went out at frame_us; its reply may come for reply_ms. */
static void check_quiet_time(uint64_t frame_us, unsigned int reply_ms)
{
	CHECK_INT(value, 0x7777);
	/* The result comes at once. */
	CHECK(sim.now_us < frame_us + 100U * MS);
	a_good_request_follows();
	CHECK_INT(sim.frame_us - frame_us, REQUEST * CHARACTER + reply_ms * MS);
	CHECK_INT(sim.closes, 0);
	omnimodbus_client_close(&client);
}

static void send_late_reply_to_another_code(struct sim *peer, const uint8_t *frame, size_t length)
{
	const uint8_t pdu[] = {0x06, 0x00, 0x29, 0x9B, 0x02};

	(void)length;
	peer->on_request = answer;
	slave_sends(frame[0], pdu, sizeof(pdu));
}

static void send_too_many_registers(struct sim *peer, const uint8_t *frame, size_t length)
{
	const uint8_t pdu[] = {0x03, 0x04, 0x12, 0x34, 0x56, 0x78};

	(void)length;
	peer->on_request = answer;
	slave_sends(frame[0], pdu, sizeof(pdu));
}

static void nothing_is_sent_until_the_time_of_a_damaged_reply_is_over(void)
{
	begin(NULL);
	flipped_byte = 5U;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CHECKSUM);
	check_quiet_time(sim.frame_us, 1000U);

	begin(NULL);
	reply_cut = 3U;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_MALFORMED);
	check_quiet_time(sim.frame_us, 1000U);

	begin(NULL);
	sim.on_request = send_late_reply_to_another_code;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_FUNCTION_MISMATCH);
	check_quiet_time(sim.frame_us, 1000U);

	begin(NULL);
	sim.on_request = send_too_many_registers;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_MALFORMED);
	check_quiet_time(sim.frame_us, 1000U);
}

static void send_with_parity_error(struct sim *peer, const uint8_t *frame, size_t length)
{
	size_t first = peer->count;

	answer(peer, frame, length);
	peer->damaged[first + 3U] = true;
	peer->on_request = answer;
}

static void a_damaged_character_is_an_error_of_the_line(void)
{
	begin(NULL);
	sim.on_request = send_with_parity_error;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_LINE);
	check_quiet_time(sim.frame_us, 1000U);
}

/* Noise first, and then the right reply, which RTU cannot tell from the reply to a new request. */
static void the_reply_behind_a_damaged_one_is_dropped(void)
{
	uint64_t frame_us;

	begin(NULL);
	server.registers[0][1] = 0x0BAD;
	flipped_byte = 1U;
	sim.on_request = send_late_reply_to_another_code;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CHECKSUM);
	frame_us = sim.frame_us;
	reply_delay_us = 700U * MS;
	slave_sends(UNIT, (const uint8_t[]){0x03, 0x02, 0x0B, 0xAD}, 4U);
	a_good_request_follows();
	CHECK(sim.frame_us >= frame_us + 1000U * MS);
	omnimodbus_client_close(&client);
}

/* A reply that ends so late that the quiet time is over: a piece of it may still come. */
static void the_line_also_pauses_after_a_damaged_reply(void)
{
	uint64_t last_byte_us;

	begin(NULL);
	reply_delay_us = 999U * MS;
	flipped_byte = 5U;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CHECKSUM);
	last_byte_us = sim.now_us;
	a_good_request_follows();
	CHECK_INT(sim.frame_us - last_byte_us, PIECE_GAP);
	omnimodbus_client_close(&client);
}

/* The next request has its own time to find the line silent. */
static void bytes_at_the_end_of_the_quiet_time_are_no_error(void)
{
	uint64_t byte_us;

	begin(NULL);
	flipped_byte = 5U;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CHECKSUM);
	byte_us = sim.frame_us + REQUEST * CHARACTER + 999U * MS;
	sim_peer_sends(&sim, (const uint8_t[]){0U, 0U}, 2U, byte_us - sim.now_us, 15U * MS);
	a_good_request_follows();
	CHECK_INT(sim.frame_us - byte_us, 15U * MS + PIECE_GAP);
	omnimodbus_client_close(&client);
}

static void a_retry_keeps_the_quiet_time_too(void)
{
	uint64_t start_us;

	begin(&(const struct omnimodbus_client_settings){.retries = 1});
	start_us = sim.now_us;
	flipped_byte = 5U;
	a_good_request_follows();
	CHECK_INT(sim.frames, 2);
	CHECK_INT(sim.frame_us - start_us, SILENCE + REQUEST * CHARACTER + 1000U * MS);
	omnimodbus_client_close(&client);
}

static void a_request_without_a_reply_is_repeated_as_often_as_set(void)
{
	begin(&(const struct omnimodbus_client_settings){.retries = 2, .reply_ms = 100});
	sim.on_request = NULL;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.frames, 3);
	CHECK_BYTES(&sim.sent[REQUEST], sim.sent, REQUEST);
	omnimodbus_client_close(&client);
}

/* Frames of other units (MSL 2.4.1: the wait goes on) */

static void send_from_another_unit_first(struct sim *peer, const uint8_t *frame, size_t length)
{
	const uint8_t other[] = {0x04, 0x04, 0x01, 0x02, 0x03, 0x04};

	slave_sends(UNIT + 1U, other, sizeof(other));
	reply_delay_us = 30U * MS;
	answer(peer, frame, length);
}

static void send_only_from_another_unit(struct sim *peer, const uint8_t *frame, size_t length)
{
	(void)peer;
	(void)length;
	slave_sends(frame[0] + 1U, (const uint8_t[]){0x03, 0x02, 0x01, 0x02}, 4U);
}

static void the_reply_of_another_unit_does_not_end_the_wait(void)
{
	begin(NULL);
	sim.on_request = send_from_another_unit_first;
	a_good_request_follows();
	CHECK_INT(sim.frames, 1);

	sim.on_request = send_only_from_another_unit;
	value = 0x7777U;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_UNIT_MISMATCH);
	CHECK_INT(sim.now_us - sim.frame_us, REQUEST * CHARACTER + 1000U * MS);
	CHECK_INT(value, 0x7777);
	/* The next request does not know of it. */
	sim.on_request = NULL;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	omnimodbus_client_close(&client);
}

static void send_a_stream_from_another_unit(struct sim *peer, const uint8_t *frame, size_t length)
{
	(void)peer;
	(void)length;
	for (unsigned int i = 0U; i < 1000U; i++) {
		reply_delay_us = i * 8U * MS;
		reply_gap_us = 1U;
		slave_sends(frame[0] + 1U, (const uint8_t[]){0x03, 0x02, 0x01, 0x02}, 4U);
	}
}

static void a_stream_of_other_frames_does_not_hold_the_request(void)
{
	begin(NULL);
	sim.on_request = send_a_stream_from_another_unit;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_UNIT_MISMATCH);
	CHECK(sim.now_us - sim.frame_us < 1100U * MS);
	omnimodbus_client_close(&client);
}

/* The program steps late, and frames of another unit wait before the right reply. */
static void a_late_step_reads_past_frames_of_another_unit(void)
{
	begin(NULL);
	sim.on_request = NULL;
	CHECK_INT(start_read(55), OMNIMODBUS_OK);
	while (sim.frames == 0U || !sim_sent(&sim, 0U)) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	for (unsigned int i = 0U; i < 3U; i++) {
		slave_sends(UNIT + 1U, (const uint8_t[]){0x03, 0x02, 0x01, 0x02}, 4U);
	}
	slave_sends(UNIT, (const uint8_t[]){0x03, 0x02, 0x10, 0x37}, 4U);
	sim.now_us += 60000U * MS;
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_OK);
	CHECK_INT(value, 0x1037);
	omnimodbus_client_close(&client);
}

/* The reply of the other unit ends when the time for the reply is over. The reply of this unit begins
 * at the same moment and comes byte by byte, so that the line never pauses. */
static void send_slowly_after_another_unit(struct sim *peer, const uint8_t *frame, size_t length)
{
	reply_delay_us = 95U * MS;
	send_only_from_another_unit(peer, frame, length);
	reply_delay_us = 95U * MS + 6U * CHARACTER;
	reply_gap_us = PIECE_GAP - MS;
	answer(peer, frame, length);
}

static void a_slow_frame_after_the_time_of_the_reply_does_not_hold_the_request(void)
{
	begin(&(const struct omnimodbus_client_settings){.reply_ms = 100});
	sim.on_request = send_slowly_after_another_unit;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_UNIT_MISMATCH);
	CHECK_INT(sim.now_us - sim.frame_us, (REQUEST + 6U) * CHARACTER + 95U * MS);
	CHECK_INT(value, 0x7777);
	omnimodbus_client_close(&client);
}

/* A piece of a frame of another unit may still come, as after any other bytes that are dropped. */
static void the_line_pauses_after_a_frame_of_another_unit(void)
{
	uint64_t last_byte_us;

	begin(&(const struct omnimodbus_client_settings){.reply_ms = 100});
	reply_delay_us = 90U * MS;
	sim.on_request = send_only_from_another_unit;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_UNIT_MISMATCH);
	last_byte_us = sim.times[sim.count - 1U];
	sim.on_request = send_from_another_unit_first;
	a_good_request_follows();
	CHECK_INT(sim.frame_us - last_byte_us, PIECE_GAP);
	/* But the right reply behind it has ended, so then the silence is enough. */
	last_byte_us = sim.times[sim.count - 1U];
	a_good_request_follows();
	CHECK_INT(sim.frame_us - last_byte_us, SILENCE);
	omnimodbus_client_close(&client);
}

/* Broadcast (MSL 2.4.1, turnaround delay) */

static void a_broadcast_waits_and_expects_no_reply(void)
{
	const uint8_t bit = 1U;

	begin(NULL);
	CHECK_INT(omnimodbus_write_register(&client, 0, 80, 0x0808), OMNIMODBUS_OK);
	CHECK_INT(server.registers[0][80], 0x0808);
	CHECK_INT(server.unit, 0);
	CHECK_INT(sim.now_us - sim.frame_us, REQUEST * CHARACTER + 100U * MS);
	CHECK_INT(omnimodbus_write_registers(&client, 0, 81, 1, &(const uint16_t){0x0909}),
		  OMNIMODBUS_OK);
	CHECK_INT(server.registers[0][81], 0x0909);
	CHECK_INT(omnimodbus_write_coil(&client, 0, 82, true), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_write_coils(&client, 0, 83, 1, &bit), OMNIMODBUS_OK);
	CHECK_INT(server.bits[OMNIMODBUS_COILS][83], 1);
	omnimodbus_client_close(&client);

	begin(&(const struct omnimodbus_client_settings){.broadcast_ms = 170, .retries = 3});
	CHECK_INT(omnimodbus_write_register(&client, 0, 80, 0x0808), OMNIMODBUS_OK);
	CHECK_INT(sim.now_us - sim.frame_us, REQUEST * CHARACTER + 170U * MS);
	CHECK_INT(sim.frames, 1);
	omnimodbus_client_close(&client);
}

/* Also when the wait is set shorter than the silence. */
static void the_line_is_silent_after_a_broadcast(void)
{
	uint64_t frame_us;

	begin(&(const struct omnimodbus_client_settings){.broadcast_ms = 1});
	CHECK_INT(omnimodbus_write_register(&client, 0, 80, 1), OMNIMODBUS_OK);
	frame_us = sim.frame_us;
	a_good_request_follows();
	CHECK_INT(sim.frame_us - frame_us, REQUEST * CHARACTER + SILENCE);
	omnimodbus_client_close(&client);
}

/* They wait in the system, because the program steps only when the broadcast has left. */
static void bytes_at_the_start_of_the_wait_are_dropped_too(void)
{
	const struct omnimodbus_request broadcast = {.function = OMNIMODBUS_WRITE_SINGLE_REGISTER,
						     .address = 80,
						     .write_registers = &(const uint16_t){1}};
	enum omnimodbus_result result = OMNIMODBUS_PENDING;

	begin(NULL);
	CHECK_INT(omnimodbus_client_start(&client, &broadcast), OMNIMODBUS_OK);
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	sim_peer_sends(&sim, (const uint8_t[]){9U, 9U, 9U}, 3U, 0U, 0U);
	sim.now_us = sim.line_free_us;
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	CHECK_INT(result, OMNIMODBUS_OK);
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

static void answer_as_unit_9(struct sim *peer, const uint8_t *frame, size_t length)
{
	(void)peer;
	slave_sends(9U, &frame[1], length - 3U);
}

static void a_reply_to_a_broadcast_is_dropped(void)
{
	const uint8_t raw[] = {0x06, 0x00, 0x29, 0x9B, 0x02};
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t length = 99U;

	begin(NULL);
	sim.on_request = answer_as_unit_9;
	CHECK_INT(omnimodbus_raw_request(&client, 0, raw, sizeof(raw), reply, sizeof(reply),
					 &length),
		  OMNIMODBUS_OK);
	CHECK_INT(length, 0);
	CHECK_INT(sim.now_us - sim.frame_us, REQUEST * CHARACTER + 100U * MS);
	sim.on_request = answer;
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

/* Echo (SER-7, the master) */

static void begin_with_echo(void)
{
	sim_init_line(&sim);
	sim.on_request = answer;
	sim.echoes = true;
	sim.transport.local_echo = true;
	start(NULL);
}

static void the_echo_is_no_reply(void)
{
	static const uint16_t registers[OMNIMODBUS_WRITE_REGISTERS_MAX] = {1};

	begin_with_echo();
	a_good_request_follows();
	CHECK_INT(omnimodbus_write_register(&client, UNIT, 90, 0x5A5A), OMNIMODBUS_OK);
	CHECK_INT(server.registers[0][90], 0x5A5A);
	CHECK_INT(omnimodbus_write_registers(&client, UNIT, 0, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     registers),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_write_register(&client, 0, 90, 0xA5A5), OMNIMODBUS_OK);
	CHECK_INT(server.registers[0][90], 0xA5A5);
	/* The echo of code 6 equals its reply, but the slave has not replied. */
	sim.on_request = NULL;
	CHECK_INT(omnimodbus_write_register(&client, UNIT, 90, 1), OMNIMODBUS_ERROR_TIMEOUT);
	CHECK_INT(sim.now_us - sim.frame_us, REQUEST * CHARACTER + 1000U * MS);
	omnimodbus_client_close(&client);
}

/* As the port on Zephyr does. */
static void a_port_that_holds_less_than_the_echo(void)
{
	static const uint16_t registers[OMNIMODBUS_WRITE_REGISTERS_MAX] = {7, 8};
	uint16_t values[OMNIMODBUS_READ_REGISTERS_MAX] = {0};

	begin_with_echo();
	sim.holds = 112U;
	CHECK_INT(omnimodbus_write_registers(&client, UNIT, 200, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     registers),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_write_registers(&client, 0, 200, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     registers),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_read_holding_registers(&client, UNIT, 200, 50, values), OMNIMODBUS_OK);
	CHECK_INT(values[1], 8);
	/* The driver says late that the request has left, and the reply has begun. */
	sim.sent_late_us = 30U * MS;
	CHECK_INT(omnimodbus_write_registers(&client, UNIT, 200, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     registers),
		  OMNIMODBUS_OK);
	a_good_request_follows();
	CHECK(sim.waits < 10U * OMNIMODBUS_RTU_FRAME_MAX);
	omnimodbus_client_close(&client);
}

static void damage_the_echo(struct sim *peer, const uint8_t *frame, size_t length)
{
	peer->bytes[peer->count - length + 4U] ^= 0x10U;
	peer->on_request = answer;
	answer(peer, frame, length);
}

/* The echo is wrong long before the request has left, so it is not taken any more. */
static void a_long_wrong_echo_is_an_error_of_the_line(void)
{
	static const uint16_t registers[OMNIMODBUS_WRITE_REGISTERS_MAX] = {1};

	begin_with_echo();
	sim.holds = 112U;
	sim.on_request = damage_the_echo;
	CHECK_INT(omnimodbus_write_registers(&client, UNIT, 200, OMNIMODBUS_WRITE_REGISTERS_MAX,
					     registers),
		  OMNIMODBUS_ERROR_LINE);
	CHECK(sim.now_us >= sim.line_free_us);
	a_good_request_follows();
	omnimodbus_client_close(&client);
}

static void a_wrong_echo_is_an_error_of_the_line(void)
{
	begin_with_echo();
	sim.on_request = damage_the_echo;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_LINE);
	check_quiet_time(sim.frame_us, 1000U);

	begin_with_echo();
	sim.on_request = damage_the_echo;
	CHECK_INT(omnimodbus_write_register(&client, 0, 80, 1), OMNIMODBUS_ERROR_LINE);
	check_quiet_time(sim.frame_us, 100U);
}

static void a_line_without_the_echo_that_is_set_fails_at_the_first_try(void)
{
	begin_with_echo();
	sim.echoes = false;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_LINE);
	CHECK_INT(omnimodbus_write_register(&client, UNIT, 90, 1), OMNIMODBUS_ERROR_TIMEOUT);
	omnimodbus_client_close(&client);

	/* A part of an echo, and then nothing. */
	begin_with_echo();
	sim.on_request = NULL;
	sim.echoes = false;
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	while (sim.frames == 0U) {
		CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	sim_peer_sends(&sim, sim.sent, 3U, 0U, 0U);
	while (omnimodbus_client_deadline(&client) != OMNIMODBUS_NEVER) {
		enum omnimodbus_result result = omnimodbus_client_step(&client);

		if (result != OMNIMODBUS_PENDING) {
			CHECK_INT(result, OMNIMODBUS_ERROR_LINE);
			break;
		}
		sim_wait(&sim, omnimodbus_client_deadline(&client));
	}
	CHECK(sim.now_us - sim.frame_us < 100U * MS);
	omnimodbus_client_close(&client);
}

/* The port */

static void a_port_that_is_gone_is_opened_again_if_set(void)
{
	begin(NULL);
	a_good_request_follows();
	sim.receive_error = OMNIMODBUS_ERROR_SYSTEM;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(sim.closes, 1);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	omnimodbus_client_close(&client);

	begin(&(const struct omnimodbus_client_settings){.reconnect = true});
	a_good_request_follows();
	sim.receive_error = OMNIMODBUS_ERROR_SYSTEM;
	a_good_request_follows();
	CHECK_INT(sim.opens, 2);
	CHECK_INT(sim.frames, 2);
	omnimodbus_client_close(&client);
}

static void the_first_request_reports_why_the_port_does_not_open(void)
{
	sim_init_line(&sim);
	sim.script[0].result = OMNIMODBUS_ERROR_NOT_SUPPORTED;
	start(NULL);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_NOT_SUPPORTED);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_CLOSED);
	omnimodbus_client_close(&client);
	CHECK_INT(sim.events, 0);
}

static void a_client_with_nothing_to_do_wants_nothing(void)
{
	begin(NULL);
	CHECK_INT(sim.events, 0);
	CHECK(omnimodbus_client_deadline(&client) == OMNIMODBUS_NEVER);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	/* A serial port can almost always take bytes, so this would end every wait at once. */
	CHECK_INT(sim.events, OMNIMODBUS_WANT_RECEIVE);
	omnimodbus_client_close(&client);
	CHECK_INT(sim.events, 0);
}

/* A transport that switches the line needs a step at a time of its own. */
static void the_transport_can_ask_for_an_earlier_step(void)
{
	uint64_t own_us;

	begin(NULL);
	CHECK_INT(start_read(1), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
	own_us = omnimodbus_client_deadline(&client);
	CHECK(own_us > sim.now_us && own_us != OMNIMODBUS_NEVER);
	sim.transport.step_us = own_us - 1U;
	CHECK_INT(omnimodbus_client_deadline(&client), own_us - 1U);
	sim.transport.step_us = own_us + 1U;
	CHECK_INT(omnimodbus_client_deadline(&client), own_us);
	/* Without a request, a step would do nothing. */
	omnimodbus_client_close(&client);
	sim.transport.step_us = 5U;
	CHECK(omnimodbus_client_deadline(&client) == OMNIMODBUS_NEVER);
}

/* The trace (API-8) */

struct trace {
	unsigned int count;
	struct omnimodbus_trace_event events[8];
	uint8_t data[8][OMNIMODBUS_RTU_FRAME_MAX];
};
static struct trace trace;

static void record(void *context, const struct omnimodbus_trace_event *event)
{
	struct trace *to = context;

	if (to->count < 8U && event->length <= sizeof(to->data[0])) {
		to->events[to->count] = *event;
		memcpy(to->data[to->count], event->data, event->length);
	}
	to->count++;
}

static const struct omnimodbus_client_settings traced = {.trace = record, .trace_context = &trace};

static void check_event(unsigned int number, bool sent, enum omnimodbus_result result,
			const uint8_t *data, size_t length)
{
	CHECK(number < trace.count);
	CHECK_INT(trace.events[number].sent, sent);
	CHECK_INT(trace.events[number].result, result);
	CHECK_INT(trace.events[number].channel, 0);
	CHECK_INT(trace.events[number].length, length);
	CHECK_BYTES(trace.data[number], data, length);
}

static void the_trace_gets_each_frame_once(void)
{
	memset(&trace, 0, sizeof(trace));
	begin(&traced);
	a_good_request_follows();
	CHECK_INT(trace.count, 2);
	check_event(0U, true, OMNIMODBUS_OK, sim.sent, REQUEST);
	check_event(1U, false, OMNIMODBUS_OK, sim.bytes, 7U);

	memset(&trace, 0, sizeof(trace));
	sim.on_request = send_from_another_unit_first;
	a_good_request_follows();
	CHECK_INT(trace.count, 3);
	check_event(1U, false, OMNIMODBUS_ERROR_UNIT_MISMATCH, &sim.bytes[7], 9U);
	check_event(2U, false, OMNIMODBUS_OK, &sim.bytes[16], 7U);
	omnimodbus_client_close(&client);
}

static void the_trace_says_why_bytes_were_dropped(void)
{
	const uint8_t late[] = {1, 2, 3};

	memset(&trace, 0, sizeof(trace));
	begin(&traced);
	sim_peer_sends(&sim, late, sizeof(late), 0U, 0U);
	reply_cut = 2U;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_MALFORMED);
	CHECK_INT(trace.count, 3);
	check_event(0U, false, OMNIMODBUS_ERROR_TIMEOUT, late, sizeof(late));
	check_event(2U, false, OMNIMODBUS_ERROR_MALFORMED, &sim.bytes[3], 5U);

	memset(&trace, 0, sizeof(trace));
	sim.on_request = send_with_parity_error;
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_LINE);
	CHECK_INT(trace.count, 2);
	check_event(1U, false, OMNIMODBUS_ERROR_LINE, &sim.bytes[8], 3U);

	memset(&trace, 0, sizeof(trace));
	sim.on_request = answer_as_unit_9;
	CHECK_INT(omnimodbus_write_register(&client, 0, 41, 1), OMNIMODBUS_OK);
	/* The rest of the damaged reply, the broadcast, and the reply that nobody may send. */
	CHECK(trace.count >= 3U);
	omnimodbus_client_close(&client);
}

int main(void)
{
	RUN(a_request_is_an_rtu_frame);
	RUN(every_call_works);
	RUN(an_exception_is_the_result);
	RUN(a_wrong_unit_sends_nothing);
	RUN(the_reserved_units_need_a_setting);
	RUN(a_raw_reply_of_unknown_length_ends_at_a_pause);
	RUN(the_line_is_silent_before_each_request);
	RUN(bytes_before_a_request_are_dropped);
	RUN(all_old_bytes_are_dropped_before_a_request);
	RUN(a_line_that_is_never_silent_ends_the_request);
	RUN(a_line_that_is_silent_too_late_ends_the_request);
	RUN(a_time_for_the_reply_shorter_than_the_silence_works);
	RUN(bytes_that_come_while_sending_are_no_reply);
	RUN(one_step_drops_all_bytes_that_came_too_early);
	RUN(one_step_drops_a_limited_number_of_bytes);
	RUN(a_port_that_fails_while_the_request_leaves_is_closed);
	RUN(the_time_for_the_reply_starts_after_the_last_stop_bit);
	RUN(a_driver_that_needs_longer_to_send_is_asked_again);
	RUN(a_request_that_does_not_leave_closes_the_port);
	RUN(a_request_that_leaves_slowly_is_no_error);
	RUN(a_reply_may_come_in_pieces);
	RUN(a_pause_inside_a_reply_ends_it);
	RUN(a_reply_that_began_in_time_may_end_later);
	RUN(a_reply_that_is_there_counts_also_after_the_limit);
	RUN(nothing_is_sent_until_the_time_of_a_damaged_reply_is_over);
	RUN(a_damaged_character_is_an_error_of_the_line);
	RUN(the_reply_behind_a_damaged_one_is_dropped);
	RUN(the_line_also_pauses_after_a_damaged_reply);
	RUN(bytes_at_the_end_of_the_quiet_time_are_no_error);
	RUN(a_retry_keeps_the_quiet_time_too);
	RUN(a_request_without_a_reply_is_repeated_as_often_as_set);
	RUN(the_reply_of_another_unit_does_not_end_the_wait);
	RUN(a_stream_of_other_frames_does_not_hold_the_request);
	RUN(a_late_step_reads_past_frames_of_another_unit);
	RUN(a_slow_frame_after_the_time_of_the_reply_does_not_hold_the_request);
	RUN(the_line_pauses_after_a_frame_of_another_unit);
	RUN(a_broadcast_waits_and_expects_no_reply);
	RUN(the_line_is_silent_after_a_broadcast);
	RUN(bytes_at_the_start_of_the_wait_are_dropped_too);
	RUN(a_reply_to_a_broadcast_is_dropped);
	RUN(the_echo_is_no_reply);
	RUN(a_port_that_holds_less_than_the_echo);
	RUN(a_wrong_echo_is_an_error_of_the_line);
	RUN(a_long_wrong_echo_is_an_error_of_the_line);
	RUN(a_line_without_the_echo_that_is_set_fails_at_the_first_try);
	RUN(a_port_that_is_gone_is_opened_again_if_set);
	RUN(the_first_request_reports_why_the_port_does_not_open);
	RUN(a_client_with_nothing_to_do_wants_nothing);
	RUN(the_transport_can_ask_for_an_earlier_step);
	RUN(the_trace_gets_each_frame_once);
	RUN(the_trace_says_why_bytes_were_dropped);
	return check_result();
}
