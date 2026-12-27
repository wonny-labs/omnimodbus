/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial transport on a pseudo terminal. The slave runs in the same thread, between the steps of
 * the client: this works only because no step waits. A pseudo terminal has no timing, no parity and
 * no RS-485.
 */
#define _XOPEN_SOURCE 700

#include "check.h"
#include "pty.h"
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <omnimodbus/client.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/serial_linux.h>

#define UNIT 9U

static const struct omnimodbus_serial_settings fast = {.baud = 115200,
						       .parity = OMNIMODBUS_PARITY_NONE};

static struct pty pty;
static struct omnimodbus_serial serial;
static struct omnimodbus_client client;
static uint16_t value;

static uint64_t now_us(void)
{
	return serial.transport.ops->now_us(serial.transport.context);
}

static void begin(const struct omnimodbus_client_settings *settings)
{
	pty_open(&pty);
	client = (struct omnimodbus_client){0};
	value = 0x7777U;
	CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, &fast), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, settings), OMNIMODBUS_OK);
}

static void end(void)
{
	omnimodbus_client_close(&client);
	pty_close(&pty);
}

static enum omnimodbus_result read_one(uint16_t address)
{
	return omnimodbus_read_holding_registers(&client, UNIT, address, 1, &value);
}

/* Reads the line and never answers, in a process of its own, for the calls that wait. Without it, the
 * bytes would never leave a pseudo terminal of macOS, which counts those that nobody has read. */
static pid_t start_listener(void)
{
	pid_t listener = fork();

	pty_require(listener >= 0, "fork");
	if (listener == 0) {
		uint8_t data[64];

		while (read(pty.line, data, sizeof(data)) > 0) {
		}
		_exit(0);
	}
	return listener;
}

static void stop_listener(pid_t listener)
{
	(void)kill(listener, SIGKILL);
	(void)waitpid(listener, NULL, 0);
}

/* An event loop of the application, with its own poll() (API-4): steps until the result is there, or
 * until the line has something for the slave. */
static enum omnimodbus_result run_until(bool line)
{
	enum omnimodbus_result result;

	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		struct pollfd entries[2] = {{.fd = line ? pty.line : -1, .events = POLLIN}};
		uint64_t deadline = omnimodbus_client_deadline(&client);
		uint64_t now = now_us();
		size_t count = omnimodbus_serial_poll_entries(&serial, &entries[1], 1U);
		int timeout = deadline > now ? (int)((deadline - now) / 1000U + 1U) : 0;

		CHECK(count <= 1U);
		pty_require(poll(entries, (nfds_t)(1U + count), timeout) >= 0, "poll");
		if ((entries[0].revents & POLLIN) != 0) {
			break;
		}
	}
	return result;
}

/* Runs one raw request, and answers it with this PDU. */
static enum omnimodbus_result exchange(const uint8_t *request, size_t request_length,
				       const uint8_t *answer, size_t answer_length, uint8_t *reply,
				       size_t *reply_length)
{
	const struct omnimodbus_request raw = {.unit = UNIT,
					       .raw = request,
					       .raw_length = request_length,
					       .reply = reply,
					       .reply_size = OMNIMODBUS_PDU_MAX,
					       .reply_length = reply_length};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	uint8_t received[OMNIMODBUS_RTU_FRAME_MAX] = {0};

	CHECK_INT(omnimodbus_client_start(&client, &raw), OMNIMODBUS_OK);
	CHECK_INT(run_until(true), OMNIMODBUS_PENDING);
	pty_receive(&pty, received, request_length + 3U);
	memcpy(&frame[1], request, request_length);
	CHECK_INT(omnimodbus_rtu_frame_finish(frame, sizeof(frame), UNIT, 247U, request_length),
		  request_length + 3U);
	CHECK_BYTES(received, frame, request_length + 3U);
	/* No slave answers before the request has left. */
	while (!serial.transport.ops->sent(&serial, 0U)) {
	}
	memcpy(&frame[1], answer, answer_length);
	pty_send(&pty, frame,
		 omnimodbus_rtu_frame_finish(frame, sizeof(frame), UNIT, 247U, answer_length));
	return run_until(false);
}

static void a_request_and_its_reply_pass_the_port(void)
{
	const uint8_t request[] = {0x03, 0x00, 0x64, 0x00, 0x01};
	const uint8_t answer[] = {0x03, 0x02, 0x12, 0x34};
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	size_t length = 0U;

	begin(NULL);
	CHECK_INT(exchange(request, sizeof(request), answer, sizeof(answer), reply, &length),
		  OMNIMODBUS_OK);
	CHECK_INT(length, sizeof(answer));
	CHECK_BYTES(reply, answer, sizeof(answer));
	end();
}

/* API-7: how often the function of the caller has switched, and when the last time. */
static struct {
	unsigned int to_sending;
	unsigned int to_receiving;
	uint64_t last_us;
} direction;

static int count_direction(void *context, bool sending)
{
	CHECK(context == &direction);
	if (sending) {
		direction.to_sending++;
	} else {
		direction.to_receiving++;
	}
	direction.last_us = now_us();
	return 0;
}

/* The clock and poll() are real here; test_serial_rts.c has the exact times. */
static void the_function_of_the_caller_switches_around_a_request(void)
{
	const struct omnimodbus_serial_settings settings = {.baud = 115200,
							    .parity = OMNIMODBUS_PARITY_NONE,
							    .mode = OMNIMODBUS_SERIAL_RTS,
							    .rts_before_ms = 20U,
							    .rts_after_ms = 20U,
							    .set_direction = count_direction,
							    .direction_context = &direction};
	const uint8_t request[] = {0x03, 0x00, 0x64, 0x00, 0x01};
	const uint8_t answer[] = {0x03, 0x02, 0x12, 0x34};
	const struct omnimodbus_request read = {.unit = UNIT,
						.function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						.quantity = 1U,
						.registers = &value};
	uint8_t reply[OMNIMODBUS_PDU_MAX];
	uint8_t received[8];
	size_t length = 0U;

	pty_open(&pty);
	client = (struct omnimodbus_client){0};
	CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, &settings), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(direction.to_receiving, 1);
	CHECK_INT(omnimodbus_client_start(&client, &read), OMNIMODBUS_OK);
	/* The request is on the line, and the port has not switched back. */
	CHECK_INT(run_until(true), OMNIMODBUS_PENDING);
	CHECK_INT(direction.to_sending, 1);
	CHECK_INT(direction.to_receiving, 1);
	CHECK(now_us() >= direction.last_us + 20000U);
	pty_receive(&pty, received, sizeof(received));
	omnimodbus_client_close(&client);
	CHECK_INT(direction.to_receiving, 2);

	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(exchange(request, sizeof(request), answer, sizeof(answer), reply, &length),
		  OMNIMODBUS_OK);
	CHECK_BYTES(reply, answer, sizeof(answer));
	CHECK_INT(direction.to_sending, 2);
	CHECK_INT(direction.to_receiving, 4);
	end();
}

/* A terminal gives many bytes a meaning: end of line, flow control, interrupt, end of file. And 0xFF
 * begins the mark of a damaged character. */
static void every_byte_passes_unchanged(void)
{
	uint8_t message[OMNIMODBUS_PDU_MAX];
	uint8_t reply[OMNIMODBUS_PDU_MAX];

	begin(NULL);
	for (unsigned int first = 0U; first < 256U; first += 64U) {
		size_t length = 0U;

		/* A code that is not public, so the bytes behind it can be any. */
		message[0] = 0x41;
		for (size_t i = 1U; i < sizeof(message); i++) {
			message[i] = (uint8_t)(first + i);
		}
		CHECK_INT(exchange(message, sizeof(message), message, sizeof(message), reply,
				   &length),
			  OMNIMODBUS_OK);
		CHECK_INT(length, sizeof(message));
		CHECK_BYTES(reply, message, sizeof(message));
	}
	memset(&message[1], 0xFF, sizeof(message) - 1U);
	CHECK_INT(exchange(message, sizeof(message), message, sizeof(message), reply,
			   &(size_t){0U}),
		  OMNIMODBUS_OK);
	CHECK_BYTES(reply, message, sizeof(message));
	end();
}

static void a_silent_line_ends_the_blocking_call(void)
{
	uint64_t start;
	uint64_t took;
	pid_t listener;

	begin(&(const struct omnimodbus_client_settings){.reply_ms = 60});
	listener = start_listener();
	start = now_us();
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	took = now_us() - start;
	CHECK(took >= 60000U);
	CHECK(took < 5000000U);
	/* The port is still good. */
	start = now_us();
	CHECK_INT(omnimodbus_write_register(&client, 0, 1, 1), OMNIMODBUS_OK);
	CHECK(now_us() - start >= 100000U);
	stop_listener(listener);
	end();
}

/* Nobody answers, and no call may wait (QUA-1). */
static void no_step_waits(void)
{
	const struct omnimodbus_request request = {.unit = UNIT,
						   .function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						   .quantity = 1,
						   .registers = &value};
	uint64_t longest = 0U;
	unsigned int steps = 0U;
	enum omnimodbus_result result;

	begin(&(const struct omnimodbus_client_settings){.reply_ms = 500});
	CHECK_INT(omnimodbus_client_start(&client, &request), OMNIMODBUS_OK);
	do {
		uint64_t start = now_us();

		result = omnimodbus_client_step(&client);
		if (now_us() - start > longest) {
			longest = now_us() - start;
		}
		steps++;
	} while (result == OMNIMODBUS_PENDING);
	CHECK_INT(result, OMNIMODBUS_ERROR_TIMEOUT);
	CHECK(steps > 10U);
	/* A slow computer can stop the test for a while. */
	CHECK(longest < 250000U);
	end();
}

static void the_entries_say_what_to_wait_for(void)
{
	struct pollfd entry = {.fd = 99};

	begin(NULL);
	/* Without a request, the port has nothing to do. */
	CHECK_INT(omnimodbus_serial_poll_entries(&serial, &entry, 1U), 0);
	serial.transport.ops->want(&serial, 0U, OMNIMODBUS_WANT_RECEIVE);
	CHECK_INT(omnimodbus_serial_poll_entries(&serial, &entry, 0U), 1);
	CHECK_INT(entry.fd, 99);
	CHECK_INT(omnimodbus_serial_poll_entries(&serial, &entry, 1U), 1);
	CHECK(entry.fd >= 0 && entry.fd != 99);
	CHECK_INT(entry.events, POLLIN);
	serial.transport.ops->want(&serial, 0U, OMNIMODBUS_WANT_SEND);
	CHECK_INT(omnimodbus_serial_poll_entries(&serial, &entry, 1U), 1);
	CHECK_INT(entry.events, POLLOUT);
	omnimodbus_client_close(&client);
	serial.transport.ops->want(&serial, 0U, OMNIMODBUS_WANT_RECEIVE);
	CHECK_INT(omnimodbus_serial_poll_entries(&serial, &entry, 1U), 0);
	end();
}

static void a_wait_ends_with_a_byte_or_at_its_time(void)
{
	uint64_t start;

	begin(NULL);
	start = now_us();
	serial.transport.ops->want(&serial, 0U, OMNIMODBUS_WANT_RECEIVE);
	serial.transport.ops->wait(&serial, start + 30500U);
	CHECK(now_us() >= start + 30500U);
	pty_send(&pty, (const uint8_t[]){1U}, 1U);
	start = now_us();
	serial.transport.ops->wait(&serial, start + 5000000U);
	CHECK(now_us() < start + 2500000U);
	end();
}

/* Bytes that came before the port was opened. */
static void old_bytes_are_gone_after_opening(void)
{
	struct omnimodbus_received received;
	uint8_t data[8];

	pty_open(&pty);
	pty_send(&pty, (const uint8_t[]){1U, 2U, 3U}, 3U);
	/* Until the system has passed them on. */
	pty_require(poll(&(struct pollfd){.fd = pty.device, .events = POLLIN}, 1, PTY_LIMIT_MS) == 1,
		    "poll");
	CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, &fast), OMNIMODBUS_OK);
	CHECK_INT(serial.transport.ops->open(&serial), OMNIMODBUS_OK);
	CHECK_INT(serial.transport.ops->receive(&serial, 0U, data, sizeof(data), &received),
		  OMNIMODBUS_OK);
	CHECK_INT(received.count, 0);
	/* It is open already, and this changes nothing. */
	CHECK_INT(serial.transport.ops->open(&serial), OMNIMODBUS_ERROR_ARGUMENT);
	pty_send(&pty, (const uint8_t[]){4U}, 1U);
	serial.transport.ops->want(&serial, 0U, OMNIMODBUS_WANT_RECEIVE);
	serial.transport.ops->wait(&serial, now_us() + 5000000U);
	CHECK_INT(serial.transport.ops->receive(&serial, 0U, data, sizeof(data), &received),
		  OMNIMODBUS_OK);
	CHECK_INT(received.count, 1);
	CHECK_INT(data[0], 4);
	serial.transport.ops->close(&serial, 0U);
	serial.transport.ops->close(&serial, 0U);
	pty_close(&pty);
}

/* The slave does not read, so the system is full; close() may not wait for it. */
static void closing_does_not_wait_for_unsent_bytes(void)
{
	static const uint8_t data[1000] = {0};
	uint64_t start;
	size_t count = 1U;

	pty_open(&pty);
	CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, &fast), OMNIMODBUS_OK);
	CHECK_INT(serial.transport.ops->open(&serial), OMNIMODBUS_OK);
	for (unsigned int i = 0U; count > 0U && i < 1000U; i++) {
		CHECK_INT(serial.transport.ops->send(&serial, 0U, data, sizeof(data), &count),
			  OMNIMODBUS_OK);
	}
	CHECK_INT(count, 0);
	/* 87 microseconds for each character at this rate, even if the pseudo terminal has none. */
	CHECK(!serial.transport.ops->sent(&serial, 0U));
	start = now_us();
	serial.transport.ops->close(&serial, 0U);
	CHECK(now_us() - start < 2000000U);
	pty_close(&pty);
}

static void sent_is_true_after_the_time_of_the_bytes(void)
{
	static const uint8_t data[100] = {0};
	uint8_t received[100];
	size_t count = 0U;
	uint64_t start;

	pty_open(&pty);
	CHECK_INT(omnimodbus_serial_linux(&serial, pty.name,
					  &(const struct omnimodbus_serial_settings){
						  .baud = 9600, .parity = OMNIMODBUS_PARITY_NONE}),
		  OMNIMODBUS_OK);
	CHECK_INT(serial.transport.ops->open(&serial), OMNIMODBUS_OK);
	start = now_us();
	CHECK_INT(serial.transport.ops->send(&serial, 0U, data, sizeof(data), &count),
		  OMNIMODBUS_OK);
	CHECK_INT(count, sizeof(data));
	pty_receive(&pty, received, sizeof(received));
	while (!serial.transport.ops->sent(&serial, 0U) && now_us() - start < 5000000U) {
	}
	/* 100 characters of 10 bits. */
	CHECK(now_us() - start >= 104100U);
	CHECK(now_us() - start < 2000000U);
	serial.transport.ops->close(&serial, 0U);
	pty_close(&pty);
}

static void open_reports_why_the_port_does_not_open(void)
{
	static const struct {
		const char *device;
		int error;
	} wrong[] = {{"/dev/omnimodbus-none", ENOENT}, {"/dev/null", ENOTTY}};

	for (size_t i = 0U; i < 2U; i++) {
		client = (struct omnimodbus_client){0};
		CHECK_INT(omnimodbus_serial_linux(&serial, wrong[i].device, NULL), OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL),
			  OMNIMODBUS_ERROR_SYSTEM);
		/* macOS says ENODEV or another for /dev/null. */
		CHECK(serial.transport.system_error == wrong[i].error || i == 1U);
		CHECK(serial.transport.system_error != 0);
	}
}

/* Otherwise the client would forget the port, and nothing could close it. */
static void a_second_open_is_refused_and_close_still_closes_the_port(void)
{
	begin(NULL);
	CHECK(serial.entry.fd >= 0);
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL),
		  OMNIMODBUS_ERROR_ARGUMENT);
	omnimodbus_client_close(&client);
	CHECK_INT(serial.entry.fd, -1);
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK(serial.entry.fd >= 0);
	end();
}

static void what_the_driver_cannot_do_is_not_supported(void)
{
	static const struct omnimodbus_serial_settings switching[] = {
		{.parity = OMNIMODBUS_PARITY_NONE, .mode = OMNIMODBUS_SERIAL_RS485},
		{.parity = OMNIMODBUS_PARITY_NONE, .mode = OMNIMODBUS_SERIAL_RTS},
	};

	pty_open(&pty);
	client = (struct omnimodbus_client){0};
	for (size_t i = 0U; i < sizeof(switching) / sizeof(switching[0]); i++) {
		CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, &switching[i]), OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL),
			  OMNIMODBUS_ERROR_NOT_SUPPORTED);
	}
#ifdef __linux__
	CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, NULL), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL),
		  OMNIMODBUS_ERROR_NOT_SUPPORTED);
#endif
	pty_close(&pty);
}

/* A slave that has no baud rate, in a process of its own: it answers each request at once. */
static pid_t start_fast_slave(void)
{
	pid_t slave = fork();

	pty_require(slave >= 0, "fork");
	while (slave == 0) {
		uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX] = {0, 0x03, 0x02, 0x12, 0x34};
		uint8_t request[8];

		pty_receive(&pty, request, sizeof(request));
		pty_send(&pty, frame,
			 omnimodbus_rtu_frame_finish(frame, sizeof(frame), UNIT, 247U, 4U));
	}
	return slave;
}

/* The request of 8 characters takes 67 ms at this baud rate, so without the setting, the reply comes
 * too early. */
static void a_line_that_ignores_the_baud_rate_needs_the_setting(void)
{
	for (unsigned int i = 0U; i < 2U; i++) {
		const struct omnimodbus_serial_settings settings = {
			.baud = 1200, .parity = OMNIMODBUS_PARITY_NONE, .ignores_baud = i == 1U};
		pid_t slave;

		pty_open(&pty);
		client = (struct omnimodbus_client){0};
		value = 0x7777U;
		CHECK_INT(omnimodbus_serial_linux(&serial, pty.name, &settings), OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_client_open(
				  &client, &serial.transport,
				  &(const struct omnimodbus_client_settings){.reply_ms = 200}),
			  OMNIMODBUS_OK);
		slave = start_fast_slave();
		CHECK_INT(read_one(1), i == 0U ? OMNIMODBUS_ERROR_TIMEOUT : OMNIMODBUS_OK);
		CHECK_INT(value, i == 0U ? 0x7777 : 0x1234);
		stop_listener(slave);
		end();
	}
}

/* A transport serves one client, also while its port is gone. */
static void check_that_others_are_refused(void)
{
	const struct omnimodbus_client_settings settings[] = {{0}, {.reconnect = true}};

	for (unsigned int i = 0U; i < 2U; i++) {
		struct omnimodbus_client other = {0};

		CHECK_INT(omnimodbus_client_open(&other, &serial.transport, &settings[i]),
			  OMNIMODBUS_ERROR_ARGUMENT);
		omnimodbus_client_close(&other);
	}
}

/* As when a USB adapter is pulled out, and put in again under the same name. */
static void a_port_that_is_gone_is_opened_again(void)
{
	char link[] = "/tmp/omnimodbus-port-XXXXXX";
	int file = mkstemp(link);
	pid_t listener;

	pty_require(file >= 0 && close(file) == 0 && unlink(link) == 0, "mkstemp");
	pty_open(&pty);
	pty_require(symlink(pty.name, link) == 0, "symlink");
	client = (struct omnimodbus_client){0};
	CHECK_INT(omnimodbus_serial_linux(&serial, link, &fast), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport,
					 &(const struct omnimodbus_client_settings){
						 .reconnect = true, .reply_ms = 50}),
		  OMNIMODBUS_OK);
	check_that_others_are_refused();
	listener = start_listener();
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_TIMEOUT);
	stop_listener(listener);
	pty_close(&pty);
	(void)unlink(link);
	CHECK_INT(read_one(1), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, ENOENT);
	pty_open(&pty);
	pty_require(symlink(pty.name, link) == 0, "symlink");
	check_that_others_are_refused();
	listener = start_listener();
	CHECK_INT(omnimodbus_write_register(&client, 0, 1, 1), OMNIMODBUS_OK);
	stop_listener(listener);
	(void)unlink(link);
	end();
}

/* Preparation, without a port */

static void the_times_follow_from_the_settings(void)
{
	static const struct {
		struct omnimodbus_serial_settings settings;
		uint32_t character_us;
		uint32_t silence_us;
		uint32_t piece_gap_us;
	} times[] = {
		/* The default: 19200 baud, 11 bits; 572.9 and 2005.2 are rounded up. */
		{{0}, 573U, 2006U, 20000U},
		{{.baud = 9600, .parity = OMNIMODBUS_PARITY_NONE}, 1042U, 3646U, 20000U},
		{{.baud = 9600, .parity = OMNIMODBUS_PARITY_ODD, .stop_bits = 2U},
		 1250U,
		 4375U,
		 20000U},
		/* Above 19200 baud, the silence is fixed. */
		{{.baud = 19201}, 573U, 1750U, 20000U},
		{{.baud = 115200, .parity = OMNIMODBUS_PARITY_NONE, .stop_bits = 1U},
		 87U,
		 1750U,
		 20000U},
		{{.baud = 4000000}, 3U, 1750U, 20000U},
		/* The gap is at least the silence. */
		{{.baud = 1200}, 9167U, 32084U, 32084U},
		{{.baud = 115200, .piece_gap_ms = 1U}, 96U, 1750U, 1750U},
		{{.baud = 115200, .piece_gap_ms = 5U}, 96U, 1750U, 5000U},
		/* The silence can only be longer. */
		{{.silence_us = 100U}, 573U, 2006U, 20000U},
		{{.silence_us = 30000U}, 573U, 30000U, 30000U},
	};

	for (size_t i = 0U; i < sizeof(times) / sizeof(times[0]); i++) {
		CHECK_INT(omnimodbus_serial_linux(&serial, "/dev/none", &times[i].settings),
			  OMNIMODBUS_OK);
		CHECK_INT(serial.transport.framing, OMNIMODBUS_FRAMING_RTU);
		CHECK_INT(serial.transport.character_us, times[i].character_us);
		CHECK_INT(serial.transport.silence_us, times[i].silence_us);
		CHECK_INT(serial.transport.piece_gap_us, times[i].piece_gap_us);
		CHECK(!serial.transport.local_echo);
	}
	CHECK_INT(omnimodbus_serial_linux(&serial, "/dev/none",
					  &(const struct omnimodbus_serial_settings){.local_echo =
											     true}),
		  OMNIMODBUS_OK);
	CHECK(serial.transport.local_echo);
}

static void wrong_arguments_are_refused(void)
{
	static const struct omnimodbus_serial_settings wrong[] = {
		{.stop_bits = 3U},
		{.parity = (enum omnimodbus_parity)3},
		{.mode = (enum omnimodbus_serial_mode)3},
		/* Nobody would call the function. */
		{.set_direction = count_direction},
		{.mode = OMNIMODBUS_SERIAL_RS485, .set_direction = count_direction},
		{.rts_on_send = (enum omnimodbus_rts_level)3},
		{.piece_gap_ms = UINT32_MAX / 1000U + 1U},
		{.mode = OMNIMODBUS_SERIAL_RS485, .ignores_baud = true},
		{.mode = OMNIMODBUS_SERIAL_RTS, .ignores_baud = true},
	};

	CHECK_INT(omnimodbus_serial_linux(NULL, "/dev/none", NULL), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_serial_linux(&serial, NULL, NULL), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_serial_linux(&serial, "", NULL), OMNIMODBUS_ERROR_ARGUMENT);
	for (size_t i = 0U; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		CHECK_INT(omnimodbus_serial_linux(&serial, "/dev/none", &wrong[i]),
			  OMNIMODBUS_ERROR_ARGUMENT);
	}
	client = (struct omnimodbus_client){0};
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL),
		  OMNIMODBUS_ERROR_ARGUMENT);
}

/* The program can build the name in memory that it uses again. */
static void the_name_of_the_device_is_copied(void)
{
	char name[OMNIMODBUS_SERIAL_DEVICE_SIZE + 1U];

	pty_open(&pty);
	client = (struct omnimodbus_client){0};
	pty_require(strlen(pty.name) < sizeof(name), "name");
	strcpy(name, pty.name);
	CHECK_INT(omnimodbus_serial_linux(&serial, name, &fast), OMNIMODBUS_OK);
	memset(name, 'x', sizeof(name));
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	end();

	/* The longest name, and one that is longer. */
	name[OMNIMODBUS_SERIAL_DEVICE_SIZE - 1U] = '\0';
	CHECK_INT(omnimodbus_serial_linux(&serial, name, NULL), OMNIMODBUS_OK);
	CHECK_INT(strlen(serial.device), OMNIMODBUS_SERIAL_DEVICE_SIZE - 1U);
	name[OMNIMODBUS_SERIAL_DEVICE_SIZE - 1U] = 'x';
	name[OMNIMODBUS_SERIAL_DEVICE_SIZE] = '\0';
	CHECK_INT(omnimodbus_serial_linux(&serial, name, NULL), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK(serial.transport.ops == NULL);
}

/* QUA-6 */
static void a_serial_line_fits_into_two_kibibytes(void)
{
	CHECK(sizeof(struct omnimodbus_client) + sizeof(struct omnimodbus_serial) <= 2048U);
}

int main(void)
{
	RUN(a_request_and_its_reply_pass_the_port);
	RUN(every_byte_passes_unchanged);
	RUN(the_function_of_the_caller_switches_around_a_request);
	RUN(a_silent_line_ends_the_blocking_call);
	RUN(no_step_waits);
	RUN(the_entries_say_what_to_wait_for);
	RUN(a_wait_ends_with_a_byte_or_at_its_time);
	RUN(old_bytes_are_gone_after_opening);
	RUN(closing_does_not_wait_for_unsent_bytes);
	RUN(sent_is_true_after_the_time_of_the_bytes);
	RUN(open_reports_why_the_port_does_not_open);
	RUN(a_second_open_is_refused_and_close_still_closes_the_port);
	RUN(what_the_driver_cannot_do_is_not_supported);
	RUN(a_line_that_ignores_the_baud_rate_needs_the_setting);
	RUN(a_port_that_is_gone_is_opened_again);
	RUN(the_times_follow_from_the_settings);
	RUN(wrong_arguments_are_refused);
	RUN(the_name_of_the_device_is_copied);
	RUN(a_serial_line_fits_into_two_kibibytes);
	return check_result();
}
