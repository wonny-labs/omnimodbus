/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server as a slave on a simulated serial line: silence, pieces, frames of other units, damaged
 * bytes, broadcast, echo, old requests, faults of the port. The clock is simulated, so each time is
 * exact. "MSL" is "MODBUS over Serial Line Specification and Implementation Guide V1.02".
 */
#include "check.h"
#include "fake_server.h"
#include "sim_transport.h"
#include <omnimodbus/client.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/server.h>

#define MS        1000U
#define UNIT      17U
#define CHARACTER 1146U
#define SILENCE   4011U
#define PIECE_GAP 20000U
#define AGE       (500U * MS) /* the default */
/* A request with one address and one quantity or value. */
#define REQUEST   8U

static struct sim sim;
static struct omnimodbus_server server;
static struct omnimodbus_server_connection connection;
static struct fake_server data;

/* Opens a slave on the line as it is. The settings need no data and no connection; without a unit it
 * is UNIT. */
static void start(const struct omnimodbus_server_settings *settings)
{
	struct omnimodbus_server_settings all = {0};

	if (settings != NULL) {
		all = *settings;
	}
	if (all.callbacks == NULL) {
		all.callbacks = &fake_callbacks;
	}
	all.context = &data;
	all.connections = &connection;
	all.connection_count = 1U;
	if (all.unit == 0U) {
		all.unit = UNIT;
	}
	data.reads = 0U;
	data.writes = 0U;
	data.failing_call = 0U;
	for (unsigned int i = 0U; i < 0x500U; i++) {
		data.registers[0][i] = (uint16_t)(0x2000U + i);
	}
	server = (struct omnimodbus_server){0};
	CHECK_INT(omnimodbus_server_open(&server, &sim.transport, &all), OMNIMODBUS_OK);
}

/* Steps and waits until a time, and until nothing is left to do at that time. */
static void run_until(uint64_t time_us)
{
	for (unsigned int steps = 0U; steps < SIM_WAITS_MAX; steps++) {
		enum omnimodbus_result result = omnimodbus_server_step(&server);
		uint64_t next;

		CHECK_INT(result, OMNIMODBUS_OK);
		if (result != OMNIMODBUS_OK) {
			return;
		}
		next = sim_next_event(&sim, omnimodbus_server_deadline(&server));
		if (next > sim.now_us && sim.now_us >= time_us) {
			return;
		}
		sim_wait(&sim, next < time_us ? next : time_us);
	}
	printf("  the slave always has something to do\n");
	exit(2);
}

static void run_for(uint64_t us)
{
	run_until(sim.now_us + us);
}

/* A slave on a fresh line that has been silent since it opened; set up more in sim afterwards. */
static void begin(const struct omnimodbus_server_settings *settings)
{
	sim_init_line(&sim);
	start(settings);
	run_for(PIECE_GAP);
}

/* The program does something else. */
static void be_busy(uint64_t us)
{
	sim.now_us += us;
}

/* A frame on the line, from the master or from another slave. */
static void line_carries(uint8_t unit, const uint8_t *pdu, size_t length, uint64_t gap_us)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];

	memcpy(&frame[1], pdu, length);
	length = omnimodbus_rtu_frame_finish(frame, sizeof(frame), unit, UINT8_MAX, length);
	CHECK(length > 0U);
	sim_peer_sends(&sim, frame, length, 0U, gap_us);
}

/* The master sends a request with an address and a quantity or value, whole at this moment. */
static void ask(uint8_t unit, uint8_t function, uint16_t address, uint16_t last)
{
	const uint8_t pdu[] = {function, (uint8_t)(address >> 8), (uint8_t)address,
			       (uint8_t)(last >> 8), (uint8_t)last};

	line_carries(unit, pdu, sizeof(pdu), 0U);
}

/* The slave has sent count frames, and the last one is this PDU from its unit. */
static void check_reply(unsigned int count, const uint8_t *pdu, size_t length)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];

	memcpy(&frame[1], pdu, length);
	length = omnimodbus_rtu_frame_finish(frame, sizeof(frame), UNIT, 247U, length);
	CHECK_INT(sim.frames, count);
	CHECK(sim.sent_count >= length);
	if (sim.sent_count >= length) {
		CHECK_BYTES(&sim.sent[sim.sent_count - length], frame, length);
	}
}

/* After whatever happened, a request behind a pause gets its reply. */
static void a_good_request_follows(void)
{
	static const uint8_t reply[] = {0x03, 0x02, 0x20, 0x37};
	unsigned int frames = sim.frames;

	run_for(AGE);
	CHECK_INT(sim.frames, frames);
	ask(UNIT, 0x03, 0x37, 1);
	run_for(AGE);
	check_reply(frames + 1U, reply, sizeof(reply));
}

/* Requests and replies */

/* The CRC of both frames comes from an independent program. */
static void a_request_gets_its_reply_after_a_silence(void)
{
	static const uint8_t request[] = {0x11, 0x03, 0x00, 0x21, 0x00, 0x02, 0x96, 0x91};
	static const uint8_t reply[] = {0x11, 0x03, 0x04, 0x20, 0x21, 0x20, 0x22, 0x29, 0xE1};
	uint64_t end_us;

	begin(NULL);
	sim_peer_sends(&sim, request, sizeof(request), 0U, CHARACTER);
	end_us = sim.now_us + (sizeof(request) - 1U) * CHARACTER;
	run_for(AGE);
	CHECK_INT(sim.sent_count, sizeof(reply));
	CHECK_BYTES(sim.sent, reply, sizeof(reply));
	/* MSL 2.5.1.1: 3.5 characters between two frames. */
	CHECK_INT(sim.frame_us, end_us + SILENCE);
	CHECK_INT(data.unit, UNIT);
	CHECK(data.peer == NULL);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* Serves one code that the library does not know. */
static size_t serve_other(const struct omnimodbus_access *access, const uint8_t *request,
			  size_t length, uint8_t *reply, size_t reply_size)
{
	(void)access;
	(void)reply_size;
	if (request[0] != 0x55U) {
		return 0U;
	}
	memcpy(reply, request, length);
	reply[1] ^= 0xFFU;
	return length;
}

/* FC-1, FC-7: each code of the server, with its reply. */
static void every_code_is_served(void)
{
	static const struct {
		uint8_t request[12];
		uint8_t length;
		uint8_t reply[8];
		uint8_t reply_length;
	} codes[] = {
		{{0x0F, 0x00, 0x15, 0x00, 0x03, 0x01, 0x05}, 7, {0x0F, 0x00, 0x15, 0x00, 0x03}, 5},
		{{0x05, 0x00, 0x16, 0xFF, 0x00}, 5, {0x05, 0x00, 0x16, 0xFF, 0x00}, 5},
		{{0x01, 0x00, 0x14, 0x00, 0x05}, 5, {0x01, 0x01, 0x0E}, 3},
		{{0x02, 0x00, 0x03, 0x00, 0x02}, 5, {0x02, 0x01, 0x02}, 3},
		{{0x06, 0x00, 0x0B, 0x4C, 0x3D}, 5, {0x06, 0x00, 0x0B, 0x4C, 0x3D}, 5},
		{{0x10, 0x00, 0x0C, 0x00, 0x02, 0x04, 0x01, 0x02, 0x03, 0x04}, 10,
		 {0x10, 0x00, 0x0C, 0x00, 0x02}, 5},
		{{0x03, 0x00, 0x0B, 0x00, 0x03}, 5, {0x03, 0x06, 0x4C, 0x3D, 0x01, 0x02, 0x03, 0x04}, 8},
		{{0x04, 0x00, 0x05, 0x00, 0x01}, 5, {0x04, 0x02, 0x77, 0x88}, 4},
		{{0x11}, 1, {0x11, 0x02, 0x2C, 0xFF}, 4},
		{{0x16, 0x00, 0x0B, 0xFF, 0x00, 0x00, 0x99}, 7,
		 {0x16, 0x00, 0x0B, 0xFF, 0x00, 0x00, 0x99}, 7},
		{{0x17, 0x00, 0x0B, 0x00, 0x01, 0x00, 0x0C, 0x00, 0x01, 0x02, 0x6A, 0x6B}, 12,
		 {0x17, 0x02, 0x4C, 0x99}, 4},
		{{0x55, 0x0F, 0x01}, 3, {0x55, 0xF0, 0x01}, 3},
		/* APS 7: a code that nobody serves, and an address that the application refuses. */
		{{0x56, 0x0F, 0x01}, 3, {0xD6, 0x01}, 2},
		{{0x07}, 1, {0x87, 0x01}, 2},
	};
	struct omnimodbus_server_callbacks callbacks = fake_callbacks;

	callbacks.other_function = serve_other;
	begin(&(const struct omnimodbus_server_settings){.callbacks = &callbacks});
	memset(data.bits, 0, sizeof(data.bits));
	data.bits[OMNIMODBUS_DISCRETE_INPUTS][4] = 1U;
	data.registers[1][5] = 0x7788U;
	data.server_id = (const uint8_t *)"\x2C\xFF";
	data.server_id_length = 2U;
	for (unsigned int i = 0U; i < sizeof(codes) / sizeof(codes[0]); i++) {
		line_carries(UNIT, codes[i].request, codes[i].length, CHARACTER);
		run_for(AGE);
		check_reply(i + 1U, codes[i].reply, codes[i].reply_length);
	}
	omnimodbus_server_close(&server);
}

static void a_refused_request_gets_an_exception(void)
{
	begin(NULL);
	data.failing_call = 1U;
	data.failing_result = OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	ask(UNIT, 0x06, 9, 1);
	run_for(AGE);
	check_reply(1U, (const uint8_t[]){0x86, 0x02}, 2U);
	CHECK_INT(data.registers[0][9], 0x2009);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* The end of a frame */

/* SER-2: a byte that comes before the end of the silence belongs to the frame, or the master has moved
 * on; both ways the request does not count. A byte behind the silence comes too late to change that. */
static void a_silence_ends_the_request(void)
{
	static const struct {
		uint32_t silence_us;
		uint32_t next_byte_us; /* after the request */
		bool answered;
	} cases[] = {
		{SILENCE, SILENCE - 1U, false}, {SILENCE, SILENCE, false},
		{SILENCE, SILENCE + 1U, true},  {9000U, 8999U, false},
		{9000U, 9001U, true},
	};

	for (unsigned int i = 0U; i < sizeof(cases) / sizeof(cases[0]); i++) {
		sim_init_line(&sim);
		sim.transport.silence_us = cases[i].silence_us;
		start(NULL);
		run_for(PIECE_GAP);
		ask(UNIT, 0x06, 3, 0x0BB0);
		sim_peer_sends(&sim, (const uint8_t[]){0x55}, 1U, cases[i].next_byte_us, 0U);
		run_for(AGE);
		CHECK_INT(sim.frames, cases[i].answered ? 1 : 0);
		CHECK_INT(data.writes, cases[i].answered ? 1 : 0);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

/* With this address, the request could be the start of a reply with 4 bytes of data. */
static void a_request_that_can_go_on_waits_for_the_piece_gap(void)
{
	begin(NULL);
	ask(UNIT, 0x03, 0x0402, 1);
	run_for(PIECE_GAP - 1U);
	CHECK_INT(sim.frames, 0);
	run_for(1);
	check_reply(1U, (const uint8_t[]){0x03, 0x02, 0x24, 0x02}, 4U);
	omnimodbus_server_close(&server);
}

/* SER-3: the system delivers the bytes in pieces up to 16 ms apart. */
static void a_request_may_come_in_pieces(void)
{
	static const uint8_t write[] = {0x10, 0x00, 0x28, 0x00, 0x02, 0x04, 0x0A, 0x0B, 0x0C, 0x0D};
	static const uint8_t reply[] = {0x10, 0x00, 0x28, 0x00, 0x02};

	begin(NULL);
	line_carries(UNIT, write, sizeof(write), 16U * MS);
	run_for(AGE);
	check_reply(1U, reply, sizeof(reply));
	CHECK_INT(data.registers[0][0x29], 0x0C0D);
	/* The transport gives out single bytes that are all there. */
	sim.receive_max = 1U;
	line_carries(UNIT, write, sizeof(write), 0U);
	run_for(AGE);
	check_reply(2U, reply, sizeof(reply));
	omnimodbus_server_close(&server);
}

/* SER-3: the longest reply of another unit and the request behind it, in blocks of every size. The
 * system hides the silence between them. */
static void a_request_behind_the_frames_of_other_units_is_answered(void)
{
	static const uint8_t reply[] = {0x03, 0x02, 0x20, 0x44};
	uint8_t other[252] = {0x04, 250U};

	for (size_t i = 2U; i < sizeof(other); i++) {
		other[i] = (uint8_t)(i * 13U);
	}
	for (size_t block = 1U; block <= 271U; block += 27U) {
		begin(NULL);
		ask(5, 0x04, 0x10, 125);
		line_carries(5, other, sizeof(other), 0U);
		ask(UNIT, 0x03, 0x44, 1);
		CHECK_INT(sim.count, 271);
		for (size_t i = 0U; i < sim.count; i++) {
			sim.times[i] += i / block * (uint64_t)MS;
		}
		run_for(AGE);
		check_reply(1U, reply, sizeof(reply));
		CHECK_INT(data.reads, 1);
		omnimodbus_server_close(&server);
	}
}

static void a_pause_inside_a_request_ends_it(void)
{
	begin(NULL);
	ask(UNIT, 0x06, 3, 0x0BB0);
	/* The last 3 bytes come 1 microsecond too late. */
	for (size_t i = 5U; i < REQUEST; i++) {
		sim.times[i] += PIECE_GAP + 1U;
	}
	run_for(AGE);
	CHECK_INT(sim.frames, 0);
	CHECK_INT(data.writes, 0);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* SER-4 */

static void other_units_and_reads_for_all_units_are_ignored(void)
{
	begin(NULL);
	ask(UNIT + 1U, 0x06, 3, 1);
	run_for(100U * MS);
	/* Two frames: the request and the equal reply of the other unit. */
	ask(5, 0x06, 3, 1);
	ask(5, 0x06, 3, 1);
	run_for(100U * MS);
	/* MSL 2.1: a broadcast has no reply, so a read makes no sense. */
	{
		uint8_t frame[REQUEST] = {UNIT, 0x03, 0x00, 0x03, 0x00, 0x01};

		/* The library refuses to build this frame. Its CRC is from an independent program. */
		frame[0] = 0U;
		frame[6] = 0x75U;
		frame[7] = 0xDBU;
		sim_peer_sends(&sim, frame, sizeof(frame), 0U, 0U);
	}
	run_for(100U * MS);
	CHECK_INT(sim.frames, 0);
	CHECK_INT(data.reads + data.writes, 0);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* The good request right behind the damaged bytes does not count either, because nobody knows where it
 * begins. */
static void damaged_bytes_are_dropped_until_a_pause(void)
{
	for (unsigned int kind = 0U; kind < 2U; kind++) {
		begin(NULL);
		ask(UNIT, 0x06, 3, 0x0BB0);
		if (kind == 0U) {
			sim.bytes[4] ^= 0x10U;
		} else {
			sim.damaged[4] = true; /* a parity error */
		}
		run_for(PIECE_GAP - 1U);
		ask(UNIT, 0x06, 4, 0x0CC0);
		run_for(PIECE_GAP - 1U);
		ask(UNIT, 0x06, 5, 0x0DD0);
		run_for(100U * MS);
		CHECK_INT(sim.frames, 0);
		CHECK_INT(data.writes, 0);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

/* A slave that starts can be inside a frame. */
static void nothing_counts_before_the_first_pause(void)
{
	sim_init_line(&sim);
	start(NULL);
	run_for(PIECE_GAP - 1U);
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(100U * MS);
	CHECK_INT(sim.frames, 0);
	CHECK_INT(data.writes, 0);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* More bytes than any frame has, without a pause; no step may go on for ever. */
static void a_line_that_never_pauses_holds_no_step(void)
{
	static uint8_t noise[4000];
	unsigned int steps = 0U;

	memset(noise, 0x11, sizeof(noise));
	begin(NULL);
	sim.receive_max = 2U;
	sim_peer_sends(&sim, noise, sizeof(noise), 0U, 0U);
	while (sim.taken < sim.count && steps < 1000U) {
		size_t taken = sim.taken;

		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		CHECK(sim.taken > taken && sim.taken - taken <= 1000U);
		/* What is left makes the next wait return at once. */
		CHECK(sim.taken == sim.count ||
		      sim_next_event(&sim, omnimodbus_server_deadline(&server)) <= sim.now_us);
		steps++;
	}
	CHECK(steps > 3U && steps < 1000U);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* Broadcast: SER-5 */

static void a_broadcast_is_carried_out_without_a_reply(void)
{
	static const uint8_t coils[] = {0x0F, 0x00, 0x30, 0x00, 0x02, 0x01, 0x03};
	static const uint8_t registers[] = {0x10, 0x00, 0x31, 0x00, 0x01, 0x02, 0xAB, 0xBA};

	begin(NULL);
	memset(data.bits, 0, sizeof(data.bits));
	ask(0, 0x05, 0x2F, 0xFF00);
	run_for(100U * MS);
	CHECK_INT(data.unit, 0);
	CHECK_INT(data.bits[OMNIMODBUS_COILS][0x2F], 1);
	ask(0, 0x06, 0x30, 0x6789);
	run_for(100U * MS);
	CHECK_INT(data.registers[0][0x30], 0x6789);
	line_carries(0, coils, sizeof(coils), CHARACTER);
	run_for(100U * MS);
	CHECK_INT(data.bits[OMNIMODBUS_COILS][0x31], 1);
	line_carries(0, registers, sizeof(registers), CHARACTER);
	run_for(100U * MS);
	CHECK_INT(data.registers[0][0x31], 0xABBA);
	CHECK_INT(data.writes, 4);
	/* Not even an exception. */
	data.failing_call = 5U;
	data.failing_result = OMNIMODBUS_ILLEGAL_DATA_VALUE;
	ask(0, 0x06, 0x30, 1);
	run_for(100U * MS);
	CHECK_INT(data.writes, 5);
	CHECK_INT(sim.sent_count, 0);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* Echo: SER-7 */

static void begin_with_echo(void)
{
	sim_init_line(&sim);
	sim.echoes = true;
	sim.transport.local_echo = true;
	start(NULL);
	run_for(PIECE_GAP);
}

/* The reply to code 6 equals its request, so a slave that reads its echo would write again. */
static void the_echo_of_a_reply_is_no_request(void)
{
	begin_with_echo();
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(AGE);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(data.writes, 1);
	CHECK_INT(sim.taken, 2U * REQUEST);
	/* The master is fast: its next request is there together with the echo. */
	ask(UNIT, 0x06, 4, 0x0CC0);
	run_for(SILENCE);
	CHECK_INT(sim.frames, 2);
	run_for(REQUEST * CHARACTER - 1U);
	ask(UNIT, 0x06, 4, 0x0CC0);
	be_busy(10U * MS);
	run_for(100U * MS);
	CHECK_INT(sim.frames, 3);
	CHECK_INT(data.writes, 3);
	/* An adapter holds the echo back, and gives it out in pieces. */
	sim.receive_max = 3U;
	ask(UNIT, 0x06, 5, 0x0DD0);
	run_for(SILENCE);
	for (size_t i = sim.taken; i < sim.count; i++) {
		sim.times[i] = sim.line_free_us + 15U * MS + (i % 2U) * 15U * MS;
	}
	run_for(AGE);
	CHECK_INT(data.writes, 4);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* The slave is slow, so the master sends the same request again before the reply has begun. What came
 * before the first byte of the reply is not its echo, although it is equal to it. */
static void a_repeated_request_is_not_taken_for_the_echo(void)
{
	begin_with_echo();
	sim.send_free_us = sim.now_us + 50U * MS;
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(20U * MS);
	CHECK_INT(data.writes, 1);
	CHECK_INT(sim.sent_count, 0);
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(30U * MS + REQUEST * CHARACTER + SILENCE);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(data.writes, 1);
	/* The echo was taken, so the next request needs only the silence before it. */
	ask(UNIT, 0x06, 4, 0x0CC0);
	run_for(AGE);
	CHECK_INT(sim.frames, 2);
	CHECK_INT(data.writes, 2);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* The first part of a frame for another unit is dropped before the reply, and then the reply is too
 * late. The rest of that frame holds a valid write for this unit, which nobody has sent. */
static void the_rest_of_a_dropped_frame_is_no_request(void)
{
	/* Code 16 with 4 registers; the data are the write. */
	uint8_t other[17] = {0x05, 0x10, 0x00, 0x00, 0x00, 0x04, 0x08};
	uint8_t *const write = &other[7];
	uint64_t start_us;

	memcpy(&write[1], (const uint8_t[]){0x06, 0x00, 0x04, 0x0C, 0xC0}, 5U);
	CHECK_INT(omnimodbus_rtu_frame_finish(write, REQUEST, UNIT, 247U, 5U), REQUEST);
	CHECK_INT(omnimodbus_rtu_frame_finish(other, sizeof(other), 5U, 247U, 14U), sizeof(other));

	begin_with_echo();
	start_us = sim.now_us;
	sim.send_free_us = start_us + 2U * AGE;
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_until(start_us + AGE - 2U * MS);
	CHECK_INT(data.writes, 1);
	sim_peer_sends(&sim, other, 7U, 0U, 0U);
	run_until(start_us + AGE + 5U * MS);
	CHECK_INT(sim.taken, REQUEST + 7U);
	sim_peer_sends(&sim, write, REQUEST, 0U, 0U);
	run_for(SILENCE + MS);
	sim_peer_sends(&sim, &other[15], 2U, 0U, 0U);
	run_for(100U * MS);
	CHECK_INT(sim.sent_count, 0);
	CHECK_INT(data.writes, 1);
	CHECK_INT(data.registers[0][4], 0x2004);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* As the port on Zephyr does. */
static void a_port_that_holds_less_than_the_echo(void)
{
	begin_with_echo();
	sim.holds = 112U;
	ask(UNIT, 0x03, 0, 100);
	run_for(SILENCE + (5U + 200U) * CHARACTER);
	CHECK_INT(sim.frames, 1);
	/* The next request comes at once, so the slave may not wait for a pause. */
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(AGE);
	CHECK_INT(sim.frames, 2);
	CHECK_INT(data.writes, 1);
	a_good_request_follows();
	/* The echo is wrong at its start. */
	ask(UNIT, 0x03, 0, 100);
	run_for(SILENCE);
	CHECK_INT(sim.frames, 4);
	sim.bytes[sim.taken] ^= 0x01U;
	run_for(AGE);
	a_good_request_follows();
	CHECK(sim.waits < 10U * OMNIMODBUS_RTU_FRAME_MAX);
	omnimodbus_server_close(&server);
}

static void a_wrong_echo_is_dropped_until_a_pause(void)
{
	begin_with_echo();
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(SILENCE);
	CHECK_INT(sim.frames, 1);
	sim.bytes[sim.count - 3U] ^= 0x01U; /* another unit sent at the same time */
	ask(UNIT, 0x06, 4, 0x0CC0);
	run_for(AGE);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(data.writes, 1);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* The setting does not fit the line, or the echo was lost. */
static void a_slave_does_not_wait_for_ever_for_an_echo(void)
{
	begin_with_echo();
	sim.echoes = false;
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(100U * MS);
	CHECK_INT(sim.frames, 1);
	a_good_request_follows();
	/* Only a part of it comes. */
	ask(UNIT, 0x06, 4, 0x0CC0);
	run_for(SILENCE);
	CHECK_INT(sim.frames, 3);
	sim_peer_sends(&sim, &sim.sent[sim.sent_count - REQUEST], 5U, 0U, 0U);
	run_for(100U * MS);
	CHECK_INT(data.writes, 2);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* Old requests: SER-10 */

/* The reply would begin after the silence, when the last look before the request was the whole age
 * ago, or 1 microsecond more. */
static void a_request_that_can_be_too_old_is_dropped(void)
{
	static const struct {
		uint32_t age_ms; /* 0: the default */
		uint64_t age_us;
	} cases[] = {{0U, AGE}, {80U, 80U * MS}};

	for (unsigned int i = 0U; i < 4U; i++) {
		const uint64_t age_us = cases[i / 2U].age_us;

		begin(&(const struct omnimodbus_server_settings){.request_age_ms =
									 cases[i / 2U].age_ms});
		ask(UNIT, 0x06, 3, 0x0BB0);
		be_busy(age_us - SILENCE + i % 2U);
		run_for(100U * MS);
		CHECK_INT(sim.frames, i % 2U == 0U ? 1 : 0);
		CHECK_INT(data.writes, i % 2U == 0U ? 1 : 0);
		/* An old broadcast is dropped, too. */
		ask(0, 0x06, 3, 0x0BB0);
		be_busy(age_us);
		run_for(100U * MS);
		CHECK_INT(data.writes, i % 2U == 0U ? 1 : 0);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

static void a_transport_that_knows_the_arrival_gives_the_exact_age(void)
{
	for (unsigned int i = 0U; i < 2U; i++) {
		sim_init_line(&sim);
		sim.transport.knows_arrival = true;
		start(NULL);
		run_for(3000U * MS);
		/* Nothing to do on a quiet line. */
		CHECK(omnimodbus_server_deadline(&server) == OMNIMODBUS_NEVER);
		be_busy(400U * MS);
		ask(UNIT, 0x06, 3, 0x0BB0);
		be_busy(AGE + i);
		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		CHECK_INT(sim.frames, i == 0U ? 1 : 0);
		CHECK_INT(data.writes, i == 0U ? 1 : 0);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

/* Without the arrival times, only a look at the line bounds the age. So the slave asks for one often
 * enough that no request in time is dropped. */
static void a_quiet_line_is_looked_at_twice_in_the_age(void)
{
	begin(NULL);
	run_for(3000U * MS);
	for (unsigned int i = 0U; i < 4U; i++) {
		CHECK(omnimodbus_server_deadline(&server) > sim.now_us);
		CHECK(omnimodbus_server_deadline(&server) <= sim.now_us + AGE / 2U);
		sim.waits = 0U;
		CHECK_INT(omnimodbus_server_run(&server, 60000), OMNIMODBUS_OK);
		CHECK_INT(sim.waits, 1);
	}
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* A transport that switches the line needs a step at a time of its own. */
static void the_transport_can_ask_for_an_earlier_step(void)
{
	uint64_t own_us;

	begin(NULL);
	own_us = omnimodbus_server_deadline(&server);
	CHECK(own_us > sim.now_us && own_us != OMNIMODBUS_NEVER);
	sim.transport.step_us = own_us - 1U;
	CHECK_INT(omnimodbus_server_deadline(&server), own_us - 1U);
	sim.transport.step_us = own_us + 1U;
	CHECK_INT(omnimodbus_server_deadline(&server), own_us);
	omnimodbus_server_close(&server);
	CHECK(omnimodbus_server_deadline(&server) == OMNIMODBUS_NEVER);
}

/* Of the master's request and its repetition, only the last can still be in time. */
static void an_old_request_with_another_one_behind_it_is_not_carried_out(void)
{
	begin(NULL);
	ask(UNIT, 0x06, 3, 0x0BB0);
	be_busy(300U * MS);
	ask(UNIT, 0x06, 4, 0x0CC0);
	run_for(100U * MS);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(data.writes, 1);
	CHECK_INT(data.registers[0][4], 0x0CC0);
	CHECK_INT(data.registers[0][3], 0x2003);
	omnimodbus_server_close(&server);
}

static uint64_t callback_us;

static enum omnimodbus_result write_slowly(const struct omnimodbus_access *access, uint16_t address,
					   uint16_t quantity, const uint16_t *registers)
{
	be_busy(callback_us);
	return fake_write_registers(access, address, quantity, registers);
}

static void a_reply_that_comes_too_late_is_not_sent(void)
{
	const struct omnimodbus_server_callbacks slow = {.write_registers = write_slowly,
							 .read_registers = fake_read_registers};

	for (unsigned int i = 0U; i < 2U; i++) {
		begin(&(const struct omnimodbus_server_settings){.callbacks = &slow});
		/* The request comes right after a look at the line. */
		callback_us = AGE - SILENCE + i;
		ask(UNIT, 0x06, 3, 0x0BB0);
		run_for(100U * MS);
		CHECK_INT(data.writes, 1);
		CHECK_INT(sim.frames, i == 0U ? 1 : 0);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

static void a_reply_that_the_driver_does_not_take_in_time_is_dropped(void)
{
	begin(NULL);
	sim.send_free_us = sim.now_us + 2U * AGE;
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(3U * AGE);
	CHECK_INT(sim.sent_count, 0);
	CHECK_INT(sim.closes, 0);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* Sending */

static void a_reply_may_leave_in_pieces(void)
{
	begin(NULL);
	sim.send_max = 1U;
	sim.small_buffer = true;
	ask(UNIT, 0x06, 3, 0x0BB0);
	run_for(100U * MS);
	check_reply(1U, (const uint8_t[]){0x06, 0x00, 0x03, 0x0B, 0xB0}, 5U);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

/* Sends a reply of 255 characters, and has just begun with it. */
static void begin_long_reply(uint32_t character_us)
{
	sim_init_line(&sim);
	sim.transport.character_us = character_us;
	sim.sent_late_us = 700U;
	start(NULL);
	run_for(PIECE_GAP);
	ask(UNIT, 0x03, 0, 125);
	run_for(SILENCE);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(sim.sent_count, 255);
}

/* A line without timing, such as a pseudo terminal: the master has the reply at once and sends again,
 * while the slave still counts the time of its bytes. The slave does not look before that is over.
 * Then nobody knows when the request came. If the reply took longer than the age, it is dropped. */
static void a_request_that_comes_while_the_slave_sends_waits_for_the_end(void)
{
	for (unsigned int i = 0U; i < 2U; i++) {
		const uint32_t character_us = i == 0U ? 1U * MS : 5U * MS;

		begin_long_reply(character_us);
		ask(UNIT, 0x06, 3, 0x0BB0);
		run_for(255U * (uint64_t)character_us);
		CHECK_INT(sim.taken, REQUEST);
		run_for(100U * MS);
		CHECK_INT(sim.taken, 2U * REQUEST);
		CHECK_INT(sim.frames, i == 0U ? 2 : 1);
		CHECK_INT(data.writes, i == 0U ? 1 : 0);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

/* A program that was busy while a long reply left. The request behind it can have come at any time
 * since the last look, which was before the reply: SER-10 does not end with a reply. */
static void a_request_from_the_time_of_a_long_reply_can_be_too_old(void)
{
	for (unsigned int i = 0U; i < 2U; i++) {
		begin_long_reply(CHARACTER);
		ask(UNIT, 0x06, 3, 0x0BB0);
		/* Its reply would begin at the limit, or 1 microsecond later. */
		be_busy(AGE - SILENCE + i);
		run_for(100U * MS);
		CHECK_INT(sim.frames, i == 0U ? 2 : 1);
		CHECK_INT(data.writes, i == 0U ? 1 : 0);
		CHECK_INT(data.registers[0][3], i == 0U ? 0x0BB0 : 0x2003);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

/* Steps until the port has failed, which must happen. */
static enum omnimodbus_result run_until_failure(void)
{
	for (unsigned int i = 0U; i < 100000U; i++) {
		enum omnimodbus_result result = omnimodbus_server_run(&server, 1000);

		if (result != OMNIMODBUS_OK) {
			return result;
		}
	}
	return OMNIMODBUS_OK;
}

/* A part of the reply is still in the driver, and could leave at any time. Closing discards it. */
static void a_reply_that_never_leaves_ends_the_server(void)
{
	for (unsigned int i = 0U; i < 2U; i++) {
		uint64_t start_us;

		begin(&(const struct omnimodbus_server_settings){.send_ms = i == 0U ? 0U : 700U});
		if (i == 0U) {
			sim.line_free_us = OMNIMODBUS_NEVER;
		} else {
			sim.send_max = 3U;
			sim.small_buffer = true;
			sim.line_free_us = OMNIMODBUS_NEVER;
		}
		start_us = sim.now_us;
		ask(UNIT, 0x06, 3, 0x0BB0);
		CHECK_INT(run_until_failure(), OMNIMODBUS_ERROR_TIMEOUT);
		CHECK(sim.now_us - start_us >= (i == 0U ? 5000U : 700U) * MS);
		CHECK(sim.now_us - start_us <= (i == 0U ? 5100U : 800U) * MS);
		CHECK_INT(sim.closes, 1);
		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_ERROR_CLOSED);
		omnimodbus_server_close(&server);
		sim.send_free_us = 0U; /* the driver has discarded its bytes */
		start(NULL);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

/* The driver goes on at the very moment when the time for the reply is over, or the program looks only
 * then. The rest of a reply after such a gap is no frame, so it does not count as sent. */
static void a_driver_that_goes_on_too_late_ends_the_server(void)
{
	for (unsigned int i = 0U; i < 3U; i++) {
		uint64_t limit_us;

		begin(&(const struct omnimodbus_server_settings){.send_ms = 700U});
		ask(UNIT, 0x06, 3, 0x0BB0);
		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		be_busy(SILENCE);
		limit_us = sim.now_us + 700U * MS + REQUEST * CHARACTER;
		if (i == 0U) {
			/* It has taken a part. */
			sim.send_max = 3U;
			sim.send_free_us = 0U;
			CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
			CHECK_INT(sim.sent_count, 3);
			sim.send_max = SIM_BYTES;
			sim.send_free_us = limit_us;
		} else {
			/* It has taken all, and the last bit leaves at the limit. */
			sim.sent_late_us = 700U * MS;
			CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
			CHECK_INT(sim.sent_count, REQUEST);
		}
		if (i == 2U) {
			be_busy(limit_us - sim.now_us - 300U);
			CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
			CHECK_INT(omnimodbus_server_deadline(&server), limit_us);
		}
		CHECK_INT(run_until_failure(), OMNIMODBUS_ERROR_TIMEOUT);
		CHECK_INT(sim.now_us, limit_us);
		CHECK_INT(sim.sent_count, i == 0U ? 3 : REQUEST);
		CHECK_INT(sim.closes, 1);
		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_ERROR_CLOSED);
		omnimodbus_server_close(&server);
	}
}

/* The port */

static void a_port_that_fails_ends_the_server(void)
{
	for (unsigned int i = 0U; i < 2U; i++) {
		begin(NULL);
		if (i == 0U) {
			sim.receive_error = OMNIMODBUS_ERROR_SYSTEM;
		} else {
			sim.send_error = OMNIMODBUS_ERROR_SYSTEM;
			ask(UNIT, 0x06, 3, 0x0BB0);
		}
		CHECK_INT(run_until_failure(), OMNIMODBUS_ERROR_SYSTEM);
		CHECK_INT(sim.closes, 1);
		/* It never uses a closed port. */
		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_ERROR_CLOSED);
		CHECK_INT(omnimodbus_server_run(&server, 10), OMNIMODBUS_ERROR_CLOSED);
		CHECK_INT(sim.closes, 1);
		omnimodbus_server_close(&server);
		start(NULL);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

/* From its open to its close, also while the port is not open. Its connection is in use, too. */
static void check_that_others_are_refused(void)
{
	const struct omnimodbus_server_settings settings = {.callbacks = &fake_callbacks,
							    .connections = &connection,
							    .connection_count = 1U,
							    .unit = UNIT};
	const struct omnimodbus_client_settings reconnect = {.reconnect = true};
	const unsigned int opens = sim.opens;
	const unsigned int closes = sim.closes;
	struct omnimodbus_server other = {0};
	struct omnimodbus_client master = {0};

	CHECK_INT(omnimodbus_server_open(&other, &sim.transport, &settings),
		  OMNIMODBUS_ERROR_ARGUMENT);
	omnimodbus_server_close(&other);
	CHECK_INT(omnimodbus_client_open(&master, &sim.transport, &reconnect),
		  OMNIMODBUS_ERROR_ARGUMENT);
	omnimodbus_client_close(&master);
	CHECK_INT(sim.opens, opens);
	CHECK_INT(sim.closes, closes);
}

static void a_transport_belongs_to_one_server_until_that_closes(void)
{
	struct omnimodbus_client master = {0};

	sim_init_line(&sim);
	sim.script[0].delay_us = 50U * MS;
	start(NULL);
	check_that_others_are_refused();
	run_for(100U * MS);
	CHECK(sim.connected);
	check_that_others_are_refused();
	a_good_request_follows();
	sim.receive_error = OMNIMODBUS_ERROR_SYSTEM;
	CHECK_INT(run_until_failure(), OMNIMODBUS_ERROR_SYSTEM);
	check_that_others_are_refused();
	CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_ERROR_CLOSED);
	omnimodbus_server_close(&server);
	/* A master may have it now, and then no slave. */
	CHECK_INT(omnimodbus_client_open(&master, &sim.transport, NULL), OMNIMODBUS_OK);
	check_that_others_are_refused();
	omnimodbus_client_close(&master);
	start(NULL);
	a_good_request_follows();
	omnimodbus_server_close(&server);
}

static void a_port_that_does_not_open_is_reported_at_once(void)
{
	const struct omnimodbus_server_settings settings = {.callbacks = &fake_callbacks,
							    .connections = &connection,
							    .connection_count = 1U,
							    .unit = UNIT};

	sim_init_line(&sim);
	sim.script[0] = (struct sim_open){OMNIMODBUS_ERROR_NOT_SUPPORTED, 0U};
	server = (struct omnimodbus_server){0};
	CHECK_INT(omnimodbus_server_open(&server, &sim.transport, &settings),
		  OMNIMODBUS_ERROR_NOT_SUPPORTED);
	CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_ERROR_ARGUMENT);
	/* A transport of a user may need time. */
	sim.script[1] = (struct sim_open){OMNIMODBUS_OK, 50U * MS};
	start(NULL);
	CHECK(!sim.connected);
	run_for(100U * MS);
	CHECK(sim.connected);
	a_good_request_follows();
	omnimodbus_server_close(&server);
	sim.script[2] = (struct sim_open){OMNIMODBUS_ERROR_SYSTEM, 50U * MS};
	start(NULL);
	CHECK_INT(run_until_failure(), OMNIMODBUS_ERROR_SYSTEM);
	omnimodbus_server_close(&server);
}

static void wrong_arguments_are_refused(void)
{
	static const uint8_t units[] = {0U, 248U, 255U};
	struct omnimodbus_server_connection many[4];
	struct omnimodbus_server_settings settings = {.callbacks = &fake_callbacks,
						      .context = &data,
						      .connections = many,
						      .connection_count = 4U,
						      .unit = 247U};

	sim_init_line(&sim);
	server = (struct omnimodbus_server){0};
	for (unsigned int i = 0U; i < sizeof(units); i++) {
		settings.unit = units[i];
		CHECK_INT(omnimodbus_server_open(&server, &sim.transport, &settings),
			  OMNIMODBUS_ERROR_ARGUMENT);
	}
	settings.unit = UNIT;
	settings.connection_count = 0U;
	CHECK_INT(omnimodbus_server_open(&server, &sim.transport, &settings),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(sim.opens, 0);
	/* The same settings as for TCP: a line uses one of the connections. */
	settings.connection_count = 4U;
	CHECK_INT(omnimodbus_server_open(&server, &sim.transport, &settings), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_server_open(&server, &sim.transport, &settings),
		  OMNIMODBUS_ERROR_ARGUMENT);
	a_good_request_follows();
	omnimodbus_server_close(&server);
	CHECK_INT(sim.closes, 1);
}

/* API-9: MSL 2.2 reserves the units 248 to 255, but some devices use them. */
static void the_reserved_units_need_a_setting(void)
{
	const struct omnimodbus_server_settings settings = {.callbacks = &fake_callbacks,
							    .context = &data,
							    .connections = &connection,
							    .connection_count = 1U,
							    .unit = 249U,
							    .unit_max = 248U};
	uint8_t reply[REQUEST] = {0U, 0x06, 0x00, 0x03, 0x00, 0x09};

	begin(&(const struct omnimodbus_server_settings){.unit = 255U, .unit_max = 255U});
	ask(255U, 0x06, 3, 9);
	run_for(AGE);
	CHECK_INT(omnimodbus_rtu_frame_finish(reply, sizeof(reply), 255U, 255U, 5U), REQUEST);
	CHECK_INT(sim.sent_count, REQUEST);
	CHECK_BYTES(sim.sent, reply, REQUEST);
	CHECK_INT(data.registers[0][3], 9);
	CHECK_INT(data.unit, 255);
	/* The other reserved units are other slaves. */
	ask(254U, 0x06, 3, 1);
	run_for(AGE);
	CHECK_INT(sim.frames, 1);
	CHECK_INT(data.registers[0][3], 9);
	omnimodbus_server_close(&server);

	/* It is a limit and not a switch. */
	CHECK_INT(omnimodbus_server_open(&server, &sim.transport, &settings),
		  OMNIMODBUS_ERROR_ARGUMENT);
}

static void close_is_allowed_at_any_time(void)
{
	/* Inside a request, before the reply, inside the reply. */
	static const uint64_t times[] = {3U * CHARACTER, 7U * CHARACTER + 100U,
					 7U * CHARACTER + SILENCE + 100U};

	for (unsigned int i = 0U; i < 3U; i++) {
		begin(NULL);
		sim_peer_sends(&sim, (const uint8_t[]){0x11, 0x03, 0x00, 0x21, 0x00, 0x02, 0x96, 0x91},
			       REQUEST, 0U, CHARACTER);
		run_for(times[i]);
		CHECK_INT(sim.frames, i == 2U ? 1 : 0);
		omnimodbus_server_close(&server);
		CHECK_INT(sim.closes, 1);
		CHECK(server.transport == NULL);
		omnimodbus_server_close(&server);
		CHECK_INT(sim.closes, 1);
		start(NULL);
		a_good_request_follows();
		omnimodbus_server_close(&server);
	}
}

/* Lock and trace */

static struct {
	unsigned int begun;
	unsigned int ended;
} lock;

static void take_lock(void *context)
{
	CHECK(context == &data);
	CHECK_INT(data.writes, lock.begun);
	lock.begun++;
}

static void release_lock(void *context)
{
	CHECK(context == &data);
	lock.ended++;
	CHECK_INT(lock.ended, lock.begun);
	CHECK_INT(data.writes, lock.begun);
}

static void one_lock_holds_for_the_whole_request(void)
{
	lock.begun = 0U;
	lock.ended = 0U;
	begin(&(const struct omnimodbus_server_settings){.begin = take_lock, .end = release_lock});
	ask(UNIT, 0x06, 3, 1);
	run_for(100U * MS);
	ask(0, 0x06, 3, 1);
	run_for(100U * MS);
	ask(5, 0x06, 3, 1);
	run_for(100U * MS);
	CHECK_INT(lock.begun, 2);
	CHECK_INT(lock.ended, 2);
	omnimodbus_server_close(&server);
}

static struct {
	unsigned int count;
	struct omnimodbus_trace_event events[8];
	uint8_t data[8][300];
} traced;

static void record(void *context, const struct omnimodbus_trace_event *event)
{
	CHECK(context == &traced);
	if (traced.count < 8U && event->length <= 300U) {
		traced.events[traced.count] = *event;
		memcpy(traced.data[traced.count], event->data, event->length);
	}
	traced.count++;
}

/* The next events of the trace, each from a place in the bytes of the line. */
static void check_event(unsigned int number, bool sent, enum omnimodbus_result result,
			const uint8_t *bytes, size_t length)
{
	CHECK(number < traced.count);
	CHECK_INT(traced.events[number].channel, 0);
	CHECK_INT(traced.events[number].sent, sent);
	CHECK_INT(traced.events[number].result, result);
	CHECK_INT(traced.events[number].length, length);
	CHECK_BYTES(traced.data[number], bytes, length);
}

/* API-8 */
static void the_trace_gets_each_frame_and_each_dropped_part(void)
{
	traced.count = 0U;
	begin(&(const struct omnimodbus_server_settings){.trace = record,
							 .trace_context = &traced});
	CHECK_INT(traced.count, 0);
	/* Another unit, and this one, together. */
	ask(5, 0x06, 1, 2);
	ask(UNIT, 0x06, 3, 4);
	run_for(100U * MS);
	CHECK_INT(traced.count, 3);
	check_event(0U, false, OMNIMODBUS_ERROR_UNIT_MISMATCH, sim.bytes, REQUEST);
	check_event(1U, false, OMNIMODBUS_OK, &sim.bytes[8], REQUEST);
	check_event(2U, true, OMNIMODBUS_OK, sim.sent, REQUEST);

	/* A wrong checksum, and what follows before the pause. */
	ask(UNIT, 0x06, 3, 4);
	sim.bytes[23] ^= 0x01U;
	run_for(MS);
	ask(UNIT, 0x06, 3, 4);
	run_for(100U * MS);
	CHECK_INT(traced.count, 5);
	check_event(3U, false, OMNIMODBUS_ERROR_CHECKSUM, &sim.bytes[16], REQUEST);
	check_event(4U, false, OMNIMODBUS_ERROR_CHECKSUM, &sim.bytes[24], REQUEST);

	/* A parity error in the last character. */
	ask(UNIT, 0x06, 3, 4);
	sim.damaged[39] = true;
	run_for(100U * MS);
	CHECK_INT(traced.count, 6);
	check_event(5U, false, OMNIMODBUS_ERROR_LINE, &sim.bytes[32], REQUEST - 1U);

	ask(UNIT, 0x06, 3, 4);
	be_busy(2U * AGE);
	run_for(100U * MS);
	CHECK_INT(traced.count, 7);
	check_event(6U, false, OMNIMODBUS_ERROR_TIMEOUT, &sim.bytes[40], REQUEST);

	/* The end of the server cuts a request. */
	sim_peer_sends(&sim, (const uint8_t[]){0x11, 0x03}, 2U, 0U, 0U);
	run_for(MS);
	omnimodbus_server_close(&server);
	CHECK_INT(traced.count, 8);
	check_event(7U, false, OMNIMODBUS_ERROR_CLOSED, &sim.bytes[48], 2U);
}

int main(void)
{
	RUN(a_request_gets_its_reply_after_a_silence);
	RUN(every_code_is_served);
	RUN(a_refused_request_gets_an_exception);
	RUN(a_silence_ends_the_request);
	RUN(a_request_that_can_go_on_waits_for_the_piece_gap);
	RUN(a_request_may_come_in_pieces);
	RUN(a_request_behind_the_frames_of_other_units_is_answered);
	RUN(a_pause_inside_a_request_ends_it);
	RUN(other_units_and_reads_for_all_units_are_ignored);
	RUN(damaged_bytes_are_dropped_until_a_pause);
	RUN(nothing_counts_before_the_first_pause);
	RUN(a_line_that_never_pauses_holds_no_step);
	RUN(a_broadcast_is_carried_out_without_a_reply);
	RUN(the_echo_of_a_reply_is_no_request);
	RUN(a_repeated_request_is_not_taken_for_the_echo);
	RUN(the_rest_of_a_dropped_frame_is_no_request);
	RUN(a_port_that_holds_less_than_the_echo);
	RUN(a_wrong_echo_is_dropped_until_a_pause);
	RUN(a_slave_does_not_wait_for_ever_for_an_echo);
	RUN(a_request_that_can_be_too_old_is_dropped);
	RUN(a_transport_that_knows_the_arrival_gives_the_exact_age);
	RUN(a_quiet_line_is_looked_at_twice_in_the_age);
	RUN(the_transport_can_ask_for_an_earlier_step);
	RUN(an_old_request_with_another_one_behind_it_is_not_carried_out);
	RUN(a_reply_that_comes_too_late_is_not_sent);
	RUN(a_reply_that_the_driver_does_not_take_in_time_is_dropped);
	RUN(a_reply_may_leave_in_pieces);
	RUN(a_request_that_comes_while_the_slave_sends_waits_for_the_end);
	RUN(a_request_from_the_time_of_a_long_reply_can_be_too_old);
	RUN(a_reply_that_never_leaves_ends_the_server);
	RUN(a_driver_that_goes_on_too_late_ends_the_server);
	RUN(a_port_that_fails_ends_the_server);
	RUN(a_transport_belongs_to_one_server_until_that_closes);
	RUN(a_port_that_does_not_open_is_reported_at_once);
	RUN(wrong_arguments_are_refused);
	RUN(the_reserved_units_need_a_setting);
	RUN(close_is_allowed_at_any_time);
	RUN(one_lock_holds_for_the_whole_request);
	RUN(the_trace_gets_each_frame_and_each_dropped_part);
	return check_result();
}
