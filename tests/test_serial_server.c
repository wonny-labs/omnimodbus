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
#include <signal.h>

#define UNIT    9U
#define MS      1000U
#define REQUEST 8U /* bytes of a frame with an address and a value */
/* For run_for(): far more than one needs, because each step without work waits. */
#define STEPS_MAX 10000U

static const struct omb_serial_settings fast = {.baud = 115200,
						.parity = OMB_PARITY_NONE};

static struct pty pty;
static struct omb_serial serial;
static struct omb_server server;
static struct omb_server_connection connection;
static uint16_t registers[4];
static struct omb_tables tables = {.holding_registers = {registers, 0U, 4U}};
static const struct omb_server_settings settings = {
	.callbacks = &omb_table_callbacks,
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

		CHECK_INT(omb_server_step(&server), OMB_OK);
		if (time_us >= end_us) {
			return false;
		}
		count = omb_serial_poll_entries(&serial, &entries[1], 1U);
		CHECK(count <= 1U);
		until_us = omb_server_deadline(&server);
		until_us = until_us < end_us ? until_us : end_us;
		pty_require(poll(entries, (nfds_t)(1U + count),
				 omb_poll_timeout(&serial.transport, until_us)) >= 0,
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
	server = (struct omb_server){0};
	CHECK_INT(omb_serial_linux_init(&serial, pty.name, &fast), OMB_OK);
	CHECK_INT(omb_server_open(&server, &serial.transport, &settings), OMB_OK);
	CHECK(!run_for(50U * MS));
}

static void end(void)
{
	omb_server_close(&server);
	pty_close(&pty);
}

/* Code 6; the reply is equal to the request. */
static void make_request(uint8_t *frame, uint16_t address, uint16_t value)
{
	const uint8_t pdu[] = {0x06, (uint8_t)(address >> 8), (uint8_t)address,
			       (uint8_t)(value >> 8), (uint8_t)value};

	memcpy(&frame[1], pdu, sizeof(pdu));
	CHECK_INT(omb_rtu_frame_finish(frame, REQUEST, UNIT, OMB_RTU_UNIT_MAX,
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
		CHECK(omb_server_deadline(&server) <= now_us() + 250U * MS);
		CHECK_INT(omb_server_run(&server, 60000), OMB_OK);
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
	enum omb_result result = OMB_OK;

	begin();
	pty_close(&pty);
	for (unsigned int i = 0U; result == OMB_OK && i < 100U; i++) {
		result = omb_server_run(&server, 100);
	}
	CHECK_INT(result, OMB_ERROR_SYSTEM);
	CHECK(serial.transport.system_error != 0);
	CHECK_INT(omb_server_step(&server), OMB_ERROR_CLOSED);
	CHECK_INT(omb_serial_poll_entries(&serial, NULL, 0U), 0);
	/* The device is still gone, and then there is one again. */
	omb_server_close(&server);
	begin();
	make_request(request, 0, 5);
	pty_send(&pty, request, sizeof(request));
	check_reply(request);
	end();
}

static void open_reports_why_the_port_does_not_open(void)
{
	static const struct omb_serial_settings rs485 = {.parity = OMB_PARITY_NONE,
							 .direction = OMB_DIRECTION_DRIVER};

	server = (struct omb_server){0};
	CHECK_INT(omb_serial_linux_init(&serial, "/dev/omnimodbus-none", NULL), OMB_OK);
	CHECK_INT(omb_server_open(&server, &serial.transport, &settings),
		  OMB_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, ENOENT);
	pty_open(&pty);
	CHECK_INT(omb_serial_linux_init(&serial, pty.name, &rs485), OMB_OK);
	CHECK_INT(omb_server_open(&server, &serial.transport, &settings),
		  OMB_ERROR_NOT_SUPPORTED);
	CHECK_INT(omb_server_step(&server), OMB_ERROR_NOT_OPEN);
	pty_close(&pty);
}

static volatile sig_atomic_t stop;

static void stop_slave(int number)
{
	(void)number;
	stop = 1;
}

/* With a request age of a minute, the slave itself asks for a step only after half of it. */
static void a_signal_ends_the_wait_of_the_slave(void)
{
	struct sigaction action = {.sa_handler = stop_slave, .sa_flags = SA_RESTART};
	struct omb_server_settings patient = settings;
	struct sigaction before;
	uint64_t start;

	patient.request_age_ms = 60000U;
	pty_open(&pty);
	CHECK_INT(omb_serial_linux_init(&serial, pty.name, &fast), OMB_OK);
	CHECK_INT(omb_server_open(&server, &serial.transport, &patient), OMB_OK);
	stop = 0;
	pty_require(sigaction(SIGALRM, &action, &before) == 0, "sigaction");
	start = now_us();
	(void)alarm(1U);
	while (stop == 0) {
		CHECK_INT(omb_server_run(&server, 30000), OMB_OK);
	}
	CHECK(now_us() - start < 15000U * MS);
	(void)sigaction(SIGALRM, &before, NULL);
	omb_server_close(&server);
	pty_close(&pty);
}

/* QUA-6 */
static void a_serial_line_fits_into_two_kibibytes(void)
{
	CHECK(sizeof(struct omb_server) + sizeof(struct omb_server_connection) +
		      sizeof(struct omb_serial) <=
	      2048U);
}

int main(void)
{
	RUN(a_request_gets_its_reply_after_a_silence);
	RUN(a_request_may_come_in_two_pieces);
	RUN(an_old_request_is_dropped);
	RUN(a_quiet_line_costs_few_steps);
	RUN(a_port_that_is_gone_ends_the_server);
	RUN(open_reports_why_the_port_does_not_open);
	RUN(a_signal_ends_the_wait_of_the_slave);
	RUN(a_serial_line_fits_into_two_kibibytes);
	return check_result();
}
