/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server as a slave on a pseudo terminal, with the real clock. The master runs in the same
 * thread, between the steps of the server. test_rtu_server.c checks the exact times.
 */
#define _XOPEN_SOURCE 700

#include "check.h"
#include "pty.h"
#include <errno.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/server.h>

#define UNIT    9U
#define MS      1000U
#define REQUEST 8U /* bytes of a frame with an address and a value */
/* For run_for(): far more than one needs, because each step without work waits. */
#define STEPS_MAX 10000U

static const struct omnimodbus_serial_settings fast = {.baud = 115200,
						       .parity = OMNIMODBUS_PARITY_NONE};

static struct pty pty;
static struct omnimodbus_serial serial;
static struct omnimodbus_server server;
static struct omnimodbus_server_connection connection;
static uint16_t registers[4];
static struct omnimodbus_tables tables = {.holding_registers = {registers, 0U, 4U}};
static const struct omnimodbus_server_settings settings = {
	.callbacks = &omnimodbus_table_callbacks,
	.context = &tables,
	.connections = &connection,
	.connection_count = 1U,
	.unit = UNIT,
};

static uint64_t now_us(void)
{
	return serial.transport.ops->now_us(serial.transport.context);
}

/* An event loop of the application, with its own poll() (API-4). Ends at the time, or when the slave
 * has sent something. */
static bool run_for(uint64_t us)
{
	const uint64_t end_us = now_us() + us;

	for (unsigned int steps = 0U; steps < STEPS_MAX; steps++) {
		struct pollfd entries[2] = {{.fd = pty.line, .events = POLLIN}};
		const uint64_t time_us = now_us();
		uint64_t until_us;
		size_t count;

		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		if (time_us >= end_us) {
			return false;
		}
		count = omnimodbus_serial_poll_entries(&serial, &entries[1], 1U);
		CHECK(count <= 1U);
		until_us = omnimodbus_server_deadline(&server);
		until_us = until_us < end_us ? until_us : end_us;
		pty_require(poll(entries, (nfds_t)(1U + count),
				 until_us > time_us ? (int)((until_us - time_us) / MS + 1U) : 0) >= 0,
			    "poll");
		if ((entries[0].revents & POLLIN) != 0) {
			return true;
		}
	}
	printf("  the slave always has something to do\n");
	exit(2);
}

/* Opens the slave and waits for the pause that it needs. */
static void begin(void)
{
	pty_open(&pty);
	memset(registers, 0, sizeof(registers));
	server = (struct omnimodbus_server){0};
	CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, &fast), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_server_open(&server, &serial.transport, &settings), OMNIMODBUS_OK);
	CHECK(!run_for(50U * MS));
}

static void end(void)
{
	omnimodbus_server_close(&server);
	pty_close(&pty);
}

/* Code 6; the reply is equal to the request. */
static void make_request(uint8_t *frame, uint16_t address, uint16_t value)
{
	const uint8_t pdu[] = {0x06, (uint8_t)(address >> 8), (uint8_t)address,
			       (uint8_t)(value >> 8), (uint8_t)value};

	memcpy(&frame[1], pdu, sizeof(pdu));
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, REQUEST, UNIT, OMNIMODBUS_RTU_UNIT_MAX,
					      sizeof(pdu)),
		  REQUEST);
}

static void check_reply(const uint8_t *request)
{
	uint8_t reply[REQUEST] = {0};
	bool answered = run_for(5000U * MS);

	CHECK(answered);
	if (answered) {
		pty_receive(&pty, reply, sizeof(reply));
		CHECK_BYTES(reply, request, sizeof(reply));
	}
}

static void a_request_gets_its_reply_after_a_silence(void)
{
	uint8_t request[REQUEST];
	uint64_t start_us;

	begin();
	for (uint16_t i = 1U; i <= 5U; i++) {
		make_request(request, 2, i);
		start_us = now_us();
		pty_send(&pty, request, sizeof(request));
		check_reply(request);
		CHECK(now_us() - start_us >= serial.transport.silence_us);
		CHECK_INT(registers[2], i);
	}
	end();
}

static void a_request_may_come_in_two_pieces(void)
{
	uint8_t request[REQUEST];

	begin();
	make_request(request, 1, 0x4321);
	pty_send(&pty, request, 3U);
	CHECK(!run_for(3U * MS));
	pty_send(&pty, &request[3], sizeof(request) - 3U);
	check_reply(request);
	/* Half a request, and a pause. */
	pty_send(&pty, request, 3U);
	CHECK(!run_for(60U * MS));
	make_request(request, 1, 0x4322);
	pty_send(&pty, request, sizeof(request));
	check_reply(request);
	CHECK_INT(registers[1], 0x4322);
	end();
}

/* SER-10: the program did something else for longer than the age of a request. */
static void an_old_request_is_dropped(void)
{
	uint8_t request[REQUEST];

	begin();
	make_request(request, 3, 0x0777);
	pty_send(&pty, request, sizeof(request));
	(void)poll(NULL, 0, 600);
	CHECK(!run_for(100U * MS));
	CHECK_INT(registers[3], 0);
	make_request(request, 3, 0x0888);
	pty_send(&pty, request, sizeof(request));
	check_reply(request);
	CHECK_INT(registers[3], 0x0888);
	end();
}

static void a_quiet_line_costs_few_steps(void)
{
	unsigned int steps = 0U;
	uint64_t start_us;

	begin();
	start_us = now_us();
	while (now_us() - start_us < 1000U * MS && steps < 100U) {
		CHECK(omnimodbus_server_deadline(&server) <= now_us() + 250U * MS);
		CHECK_INT(omnimodbus_server_run(&server, 60000), OMNIMODBUS_OK);
		steps++;
	}
	/* Each step is followed by a wait of a quarter of a second. */
	CHECK(steps <= 6U);
	end();
}

/* As when a USB adapter is pulled out. */
static void a_port_that_is_gone_ends_the_server(void)
{
	uint8_t request[REQUEST];
	enum omnimodbus_result result = OMNIMODBUS_OK;

	begin();
	pty_close(&pty);
	for (unsigned int i = 0U; result == OMNIMODBUS_OK && i < 100U; i++) {
		result = omnimodbus_server_run(&server, 100);
	}
	CHECK_INT(result, OMNIMODBUS_ERROR_SYSTEM);
	CHECK(serial.transport.system_error != 0);
	CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_ERROR_CLOSED);
	CHECK_INT(omnimodbus_serial_poll_entries(&serial, NULL, 0U), 0);
	/* The device is still gone, and then there is one again. */
	omnimodbus_server_close(&server);
	begin();
	make_request(request, 0, 5);
	pty_send(&pty, request, sizeof(request));
	check_reply(request);
	end();
}

static void open_reports_why_the_port_does_not_open(void)
{
	static const struct omnimodbus_serial_settings rs485 = {.parity = OMNIMODBUS_PARITY_NONE,
								.mode = OMNIMODBUS_SERIAL_RS485};

	server = (struct omnimodbus_server){0};
	CHECK_INT(omnimodbus_serial_linux(&serial, "/dev/omnimodbus-none", NULL), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_server_open(&server, &serial.transport, &settings),
		  OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, ENOENT);
	pty_open(&pty);
	CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, &rs485), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_server_open(&server, &serial.transport, &settings),
		  OMNIMODBUS_ERROR_NOT_SUPPORTED);
	CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_ERROR_ARGUMENT);
	pty_close(&pty);
}

/* QUA-6 allows 2 KiB for each serial line. On Linux, 1 KiB is enough, with the server. */
static void a_serial_line_fits_into_one_kibibyte(void)
{
	CHECK(sizeof(struct omnimodbus_server) + sizeof(struct omnimodbus_server_connection) +
		      sizeof(struct omnimodbus_serial) <=
	      1024U);
}

int main(void)
{
	RUN(a_request_gets_its_reply_after_a_silence);
	RUN(a_request_may_come_in_two_pieces);
	RUN(an_old_request_is_dropped);
	RUN(a_quiet_line_costs_few_steps);
	RUN(a_port_that_is_gone_ends_the_server);
	RUN(open_reports_why_the_port_does_not_open);
	RUN(a_serial_line_fits_into_one_kibibyte);
	return check_result();
}
