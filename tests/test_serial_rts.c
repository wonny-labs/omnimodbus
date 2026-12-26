/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * RTS control by the library (API-7): the order and the times of the calls to the driver, for a
 * master and a slave. The test takes the source file with its system calls and its clock replaced by
 * those of a port with 9600 baud. Only a real adapter shows whether the driver follows these calls.
 */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "check.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/serial.h>
#endif

#include <omnimodbus/client.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/server.h>

#define MS        1000U
#define CHARACTER 1146U
#define UNIT      17U
#define EVENTS    32U
#define FIFO      16U /* characters that TIOCOUTQ does not count */
/* poll() counts in milliseconds, and an empty transmitter is found by asking every millisecond. */
#define LATE      (2U * MS + 100U)

enum event {
	NOTHING,
	RTS_HIGH,
	RTS_LOW,
	SENDING,   /* from the function of the caller */
	RECEIVING, /* the same */
	WRITTEN,
	CLOSED,
};

static struct {
	uint64_t now_us;
	struct termios settings;
	enum event events[EVENTS];
	uint64_t times[EVENTS];
	unsigned int count;

	uint64_t starts_late_us; /* from write() to the first bit */
	uint64_t line_end_us;    /* the last stop bit */
	size_t write_max;        /* bytes for each call; 0: any number */
	unsigned int refused;    /* so many calls of write() find no space */
	int write_error;
	bool hides_transmitter; /* the driver does not have TIOCSERGETLSR */
	unsigned int early;     /* so many times, TIOCOUTQ says too early that all has left */
	bool counts_all;        /* TIOCOUTQ counts the FIFO too */
	int queue_error;        /* of TIOCOUTQ */
	int transmitter_error;  /* of TIOCSERGETLSR */
	bool keeps_hang_up;     /* the driver does not take HUPCL away */
	bool switches_itself;   /* the RS-485 mode of the driver is on */
	int modem_error;        /* of the calls for RTS */
	int sending_error;      /* of the function of the caller */
	int receiving_error;
	unsigned int receiving_errors; /* so many times; 0: always */

	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX]; /* that the port has sent */
	size_t length;
	uint8_t input[OMNIMODBUS_RTU_FRAME_MAX];
	size_t input_length;
	uint64_t input_us;

	bool may_wait;
	unsigned int waits;
} port;

static void happened(enum event event)
{
	CHECK(port.count < EVENTS);
	if (port.count < EVENTS) {
		port.events[port.count] = event;
		port.times[port.count] = port.now_us;
		port.count++;
	}
}

static int fail_with(int error)
{
	errno = error;
	return -1;
}

static int fake_clock_gettime(int clock, struct timespec *now)
{
	(void)clock;
	now->tv_sec = (time_t)(port.now_us / 1000000U);
	now->tv_nsec = (long)(port.now_us % 1000000U) * 1000L;
	return 0;
}

static int fake_poll(struct pollfd *entries, nfds_t count, int timeout)
{
	uint64_t until_us = port.now_us + (uint64_t)timeout * MS;

	/* QUA-1: only a wait may wait. */
	CHECK(port.may_wait);
	CHECK(timeout >= 0);
	if (++port.waits > 10000U) {
		printf("  the program never waits for long\n");
		exit(2);
	}
	if (count > 0U && (entries[0].events & POLLOUT) != 0) {
		return 1;
	}
	if (count > 0U && (entries[0].events & POLLIN) != 0 && port.input_length > 0U &&
	    port.input_us < until_us) {
		until_us = port.input_us > port.now_us ? port.input_us : port.now_us;
	}
	port.now_us = until_us;
	return 0;
}

static int fake_close(int descriptor)
{
	happened(CLOSED);
	return close(descriptor);
}

static ssize_t fake_read(int descriptor, void *data, size_t size)
{
	size_t count = port.input_length;

	(void)descriptor;
	if (count == 0U || port.now_us < port.input_us) {
		return fail_with(EAGAIN);
	}
	count = count < size ? count : size;
	memcpy(data, port.input, count);
	port.input_length -= count;
	memmove(port.input, &port.input[count], port.input_length);
	return (ssize_t)count;
}

static ssize_t fake_write(int descriptor, const void *data, size_t size)
{
	size_t count = port.write_max != 0U && port.write_max < size ? port.write_max : size;

	(void)descriptor;
	if (port.write_error != 0) {
		return fail_with(port.write_error);
	}
	if (port.refused > 0U) {
		port.refused--;
		return fail_with(EAGAIN);
	}
	happened(WRITTEN);
	if (port.line_end_us < port.now_us + port.starts_late_us) {
		port.line_end_us = port.now_us + port.starts_late_us;
	}
	port.line_end_us += count * CHARACTER;
	memcpy(&port.frame[port.length], data, count);
	port.length += count;
	return (ssize_t)count;
}

static int fake_tcgetattr(int descriptor, struct termios *settings)
{
	(void)descriptor;
	*settings = port.settings;
	return 0;
}

static int fake_tcsetattr(int descriptor, int when, const struct termios *settings)
{
	(void)descriptor;
	(void)when;
	port.settings = *settings;
	if (port.keeps_hang_up) {
		port.settings.c_cflag |= HUPCL;
	}
	return 0;
}

static int fake_tcflush(int descriptor, int queue)
{
	(void)descriptor;
	if (queue != TCIFLUSH) {
		port.line_end_us = port.now_us;
	}
	return 0;
}

static int fake_ioctl(int descriptor, unsigned long request, ...)
{
	const uint64_t left_us =
		port.line_end_us > port.now_us ? port.line_end_us - port.now_us : 0U;
	const uint64_t left = (left_us + CHARACTER - 1U) / CHARACTER;
	va_list arguments;
	int *argument;

	(void)descriptor;
	va_start(arguments, request);
	argument = va_arg(arguments, int *);
	va_end(arguments);
	if (request == (unsigned long)TIOCOUTQ) {
		if (port.queue_error != 0) {
			return fail_with(port.queue_error);
		}
		*argument = left > FIFO ? (int)(left - FIFO) : 0;
		if (port.early > 0U) {
			port.early--;
			*argument = 0;
		} else if (port.counts_all) {
			*argument = (int)left;
		}
		return 0;
	}
#ifdef TIOCSERGETLSR
	if (request == (unsigned long)TIOCSERGETLSR && port.transmitter_error != 0) {
		return fail_with(port.transmitter_error);
	}
	if (request == (unsigned long)TIOCSERGETLSR && !port.hides_transmitter) {
		*argument = left == 0U ? TIOCSER_TEMT : 0;
		return 0;
	}
#endif
#ifdef __linux__
	if (request == (unsigned long)TIOCGRS485 && port.switches_itself) {
		*(struct serial_rs485 *)(void *)argument =
			(struct serial_rs485){.flags = SER_RS485_ENABLED};
		return 0;
	}
#endif
	if (request == (unsigned long)TIOCMBIS || request == (unsigned long)TIOCMBIC) {
		CHECK_INT(*argument, TIOCM_RTS);
		if (port.modem_error != 0) {
			return fail_with(port.modem_error);
		}
		happened(request == (unsigned long)TIOCMBIS ? RTS_HIGH : RTS_LOW);
		return 0;
	}
	return fail_with(ENOTTY);
}

#define clock_gettime(...) fake_clock_gettime(__VA_ARGS__)
#define poll(...)          fake_poll(__VA_ARGS__)
#define close(...)         fake_close(__VA_ARGS__)
#define read(...)          fake_read(__VA_ARGS__)
#define write(...)         fake_write(__VA_ARGS__)
#define tcgetattr(...)     fake_tcgetattr(__VA_ARGS__)
#define tcsetattr(...)     fake_tcsetattr(__VA_ARGS__)
#define tcflush(...)       fake_tcflush(__VA_ARGS__)
#define ioctl(...)         fake_ioctl(__VA_ARGS__)
#include "../src/serial_linux.c"

/* In place of serial_linux_baud.c. */
int omnimodbus_serial_set_baud(int descriptor, uint32_t baud)
{
	(void)descriptor;
	(void)baud;
	return ENOTSUP;
}

static struct omnimodbus_serial serial;
static struct omnimodbus_client client;
static struct omnimodbus_server server;
static struct omnimodbus_server_connection connection;
static uint16_t registers[4];
static struct omnimodbus_tables tables = {.holding_registers = {registers, 0, 4}};
static uint16_t value;

static int switch_direction(void *context, bool sending)
{
	CHECK(context == &port);
	happened(sending ? SENDING : RECEIVING);
	if (sending) {
		return port.sending_error;
	}
	if (port.receiving_error != 0 && port.receiving_errors > 0U && --port.receiving_errors == 0U) {
		const int last = port.receiving_error;

		port.receiving_error = 0;
		return last;
	}
	return port.receiving_error;
}

/* The line carries a frame of 8 or fewer bytes to the port, whole after delay_us. */
static void line_carries(const uint8_t *pdu, size_t length, uint64_t delay_us)
{
	memcpy(&port.input[1], pdu, length);
	port.input_length =
		omnimodbus_rtu_frame_finish(port.input, sizeof(port.input), UNIT, 247U, length);
	port.input_us = port.now_us + delay_us;
}

static void prepare(struct omnimodbus_serial_settings settings)
{
	memset(&port, 0, sizeof(port));
	port.now_us = 1000000U;
	port.settings.c_cflag = HUPCL;
	settings.baud = 9600U;
	CHECK_INT(omnimodbus_serial_linux(&serial, "/dev/null", &settings), OMNIMODBUS_OK);
	client = (struct omnimodbus_client){0};
	server = (struct omnimodbus_server){0};
	value = 0x7777U;
}

static void begin_master(struct omnimodbus_serial_settings settings)
{
	prepare(settings);
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
}

static void wait_for_step(uint64_t deadline_us)
{
	port.may_wait = true;
	serial.transport.ops->wait(serial.transport.context, deadline_us);
	port.may_wait = false;
}

static void start_read(void)
{
	const struct omnimodbus_request request = {.unit = UNIT,
						   .function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						   .quantity = 1U,
						   .registers = &value};

	CHECK_INT(omnimodbus_client_start(&client, &request), OMNIMODBUS_OK);
	port.length = 0U;
}

/* Reads one register. The device replies 5 ms after the last bit. */
static enum omnimodbus_result read_one(void)
{
	static const uint8_t reply[] = {0x03, 0x02, 0x12, 0x34};
	enum omnimodbus_result result;
	bool asked = false;

	start_read();
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		if (port.length == 8U && !asked) {
			asked = true;
			line_carries(reply, sizeof(reply), port.line_end_us - port.now_us + 5U * MS);
		}
		wait_for_step(omnimodbus_client_deadline(&client));
	}
	return result;
}

/* These events, and no other, have come since the event first. */
static void check_events(unsigned int first, const enum event *events, unsigned int count)
{
	CHECK_INT(port.count, first + count);
	for (unsigned int i = 0U; i < count && first + i < port.count; i++) {
		CHECK_INT(port.events[first + i], events[i]);
	}
}
#define CHECK_EVENTS(first, ...)                                                                   \
	check_events(first, (const enum event[]){__VA_ARGS__},                                     \
		     sizeof((const enum event[]){__VA_ARGS__}) / sizeof(enum event))

/* The event came at this time, or a little later. */
static void check_time(unsigned int event, uint64_t time_us)
{
	CHECK(port.times[event] >= time_us);
	CHECK(port.times[event] <= time_us + LATE);
}

/* Order and times */

static void rts_is_high_from_before_the_first_bit_to_after_the_last(void)
{
	begin_master((struct omnimodbus_serial_settings){
		.mode = OMNIMODBUS_SERIAL_RTS, .rts_before_ms = 3U, .rts_after_ms = 2U});
	/* The port listens from the start. */
	CHECK_EVENTS(0U, RTS_LOW);
	for (unsigned int i = 1U; i <= 4U; i += 3U) {
		port.waits = 0U;
		CHECK_INT(read_one(), OMNIMODBUS_OK);
		CHECK_INT(value, 0x1234);
		CHECK_EVENTS(i, RTS_HIGH, WRITTEN, RTS_LOW);
		check_time(i + 1U, port.times[i] + 3U * MS);
		check_time(i + 2U, port.line_end_us + 2U * MS);
		/* The delays are waits, and no busy loop. */
		CHECK(port.waits <= 20U);
		/* Asked again, nothing changes. */
		CHECK(serial_sent(&serial, 0U));
		CHECK_INT(port.count, i + 3U);
	}
	omnimodbus_client_close(&client);
	CHECK_EVENTS(7U, CLOSED);
}

static void without_delays_only_the_transmitter_counts(void)
{
	begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS,
							 .rts_on_send = OMNIMODBUS_RTS_HIGH});
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	CHECK_EVENTS(0U, RTS_LOW, RTS_HIGH, WRITTEN, RTS_LOW);
	CHECK_INT(port.times[2], port.times[1]);
	check_time(3U, port.line_end_us);
	omnimodbus_client_close(&client);
}

/* If the program is killed while it sends, the system makes RTS low and so frees the line. */
static void rts_goes_low_with_the_program_if_this_frees_the_line(void)
{
	prepare((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS});
	port.settings.c_cflag = 0U; /* as a program before may have left it */
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK((port.settings.c_cflag & HUPCL) != 0U);
	omnimodbus_client_close(&client);

	/* The other modes do not change it. */
	prepare((struct omnimodbus_serial_settings){0});
	port.settings.c_cflag = 0U;
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK((port.settings.c_cflag & HUPCL) == 0U);
	omnimodbus_client_close(&client);

	/* Here RTS would go low and hold the line, but the driver does not take the flag away. */
	prepare((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS,
						    .rts_on_send = OMNIMODBUS_RTS_LOW});
	port.keeps_hang_up = true;
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(read_one(), OMNIMODBUS_ERROR_NOT_SUPPORTED);
	omnimodbus_client_close(&client);
}

/* The program only knows when it gave the bytes to the driver, not when the first bit leaves. */
static void rts_waits_for_a_driver_that_starts_late(void)
{
#ifdef TIOCSERGETLSR
	begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS});
	port.starts_late_us = 9U * MS;
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	CHECK_EVENTS(0U, RTS_LOW, RTS_HIGH, WRITTEN, RTS_LOW);
	check_time(3U, port.line_end_us);
	omnimodbus_client_close(&client);
#endif
	/* A driver that cannot tell: the time of the bytes and the delay count. */
	begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS,
							 .rts_after_ms = 4U});
	port.hides_transmitter = true;
	port.starts_late_us = 3U * MS;
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	check_time(3U, port.line_end_us + 1U * MS);
	omnimodbus_client_close(&client);
}

static void rts_can_be_low_while_the_port_sends(void)
{
	begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS,
							 .rts_on_send = OMNIMODBUS_RTS_LOW});
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	CHECK_EVENTS(0U, RTS_HIGH, RTS_LOW, WRITTEN, RTS_HIGH);
	/* With this flag, closing the port would make RTS low, and the port would hold the line. */
	CHECK((port.settings.c_cflag & HUPCL) == 0U);
	omnimodbus_client_close(&client);

	/* The other modes leave both alone. */
	begin_master((struct omnimodbus_serial_settings){0});
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	CHECK_EVENTS(0U, WRITTEN);
	CHECK((port.settings.c_cflag & HUPCL) != 0U);
	omnimodbus_client_close(&client);
}

static void a_function_of_the_caller_takes_the_place_of_rts(void)
{
	begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS,
							 .rts_before_ms = 1U,
							 .rts_after_ms = 1U,
							 .set_direction = switch_direction,
							 .direction_context = &port});
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	CHECK_EVENTS(0U, RECEIVING, SENDING, WRITTEN, RECEIVING);
	check_time(2U, port.times[1] + 1U * MS);
	check_time(3U, port.line_end_us + 1U * MS);
	/* The library does not touch RTS, so closing may do so as before. */
	CHECK((port.settings.c_cflag & HUPCL) != 0U);
	omnimodbus_client_close(&client);
}

/* As when the last characters go from one buffer to the next at the moment of the question. */
static void a_driver_may_say_too_early_that_all_has_left(void)
{
	begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS,
							 .rts_after_ms = 2U});
	port.hides_transmitter = true;
	port.counts_all = true;
	port.starts_late_us = 9U * MS;
	port.early = 1U;
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	CHECK_EVENTS(0U, RTS_LOW, RTS_HIGH, WRITTEN, RTS_LOW);
	/* The delay counts from the real end. */
	check_time(3U, port.line_end_us + 2U * MS);
	CHECK(port.waits <= 30U);
	omnimodbus_client_close(&client);
}

/* The line carries the echo of the request, and right behind it a reply. */
static enum omnimodbus_result read_with_echo(const uint8_t *echo, size_t length)
{
	static const uint8_t reply[] = {0x03, 0x02, 0x12, 0x34};
	enum omnimodbus_result result;
	bool asked = false;

	start_read();
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		if (port.length == 8U && !asked) {
			asked = true;
			line_carries(reply, sizeof(reply), port.line_end_us - port.now_us);
			memmove(&port.input[length], port.input, port.input_length);
			memcpy(port.input, echo, length);
			port.input_length += length;
		}
		wait_for_step(omnimodbus_client_deadline(&client));
	}
	return result;
}

static void the_line_may_return_the_sent_bytes(void)
{
	const struct omnimodbus_serial_settings settings = {.mode = OMNIMODBUS_SERIAL_RTS,
							    .rts_before_ms = 1U,
							    .rts_after_ms = 1U,
							    .set_direction = switch_direction,
							    .direction_context = &port,
							    .local_echo = true};
	static const uint8_t pdu[] = {0x03, 0x00, 0x00, 0x00, 0x01};
	uint8_t echo[8];

	memcpy(&echo[1], pdu, sizeof(pdu));
	CHECK_INT(omnimodbus_rtu_frame_finish(echo, sizeof(echo), UNIT, 247U, sizeof(pdu)),
		  sizeof(echo));
	begin_master(settings);
	CHECK_INT(read_with_echo(echo, sizeof(echo)), OMNIMODBUS_OK);
	CHECK_INT(value, 0x1234);
	CHECK_EVENTS(0U, RECEIVING, SENDING, WRITTEN, RECEIVING);
	omnimodbus_client_close(&client);

	/* After a wrong echo, the client does not look at the line again. The port must be free all
	 * the same when the request ends, also if the first try to free it fails. */
	echo[4] ^= 1U;
	begin_master(settings);
	port.receiving_error = EPERM;
	port.receiving_errors = 1U;
	CHECK_INT(read_with_echo(echo, sizeof(echo)), OMNIMODBUS_ERROR_LINE);
	CHECK_EVENTS(0U, RECEIVING, SENDING, WRITTEN, RECEIVING, RECEIVING);
	/* The next request reports the failure, and the one after it opens the port again. */
	CHECK_INT(read_with_echo(echo, sizeof(echo)), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EPERM);
	CHECK_EVENTS(5U, CLOSED);
	omnimodbus_client_close(&client);
}

static void a_driver_may_take_the_frame_in_parts(void)
{
	begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS});
	port.write_max = 3U;
	port.refused = 2U;
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	CHECK_EVENTS(0U, RTS_LOW, RTS_HIGH, WRITTEN, WRITTEN, WRITTEN, RTS_LOW);
	/* No gap: each part comes before the one before it has left. */
	CHECK(port.line_end_us == port.times[2] + 8U * CHARACTER);
	check_time(5U, port.line_end_us);
	omnimodbus_client_close(&client);
}

/* Steps the slave until its reply has left and it listens again, but for at most 100 ms. */
static void serve(void)
{
	const uint64_t end_us = port.now_us + 100U * MS;

	port.length = 0U;
	while (port.now_us < end_us) {
		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		wait_for_step(omnimodbus_server_deadline(&server) < end_us
				      ? omnimodbus_server_deadline(&server)
				      : end_us);
	}
}

static void a_slave_switches_for_its_reply_only(void)
{
	static const uint8_t request[] = {0x03, 0x00, 0x01, 0x00, 0x01};
	const struct omnimodbus_server_settings settings = {.callbacks = &omnimodbus_table_callbacks,
							    .context = &tables,
							    .connections = &connection,
							    .connection_count = 1U,
							    .unit = UNIT};

	prepare((struct omnimodbus_serial_settings){
		.mode = OMNIMODBUS_SERIAL_RTS, .rts_before_ms = 3U, .rts_after_ms = 2U});
	registers[1] = 0x4321U;
	CHECK_INT(omnimodbus_server_open(&server, &serial.transport, &settings), OMNIMODBUS_OK);
	serve();
	CHECK_EVENTS(0U, RTS_LOW);
	for (unsigned int i = 1U; i <= 4U; i += 3U) {
		line_carries(request, sizeof(request), 5U * MS);
		port.waits = 0U;
		serve();
		CHECK_EVENTS(i, RTS_HIGH, WRITTEN, RTS_LOW);
		check_time(i + 1U, port.times[i] + 3U * MS);
		check_time(i + 2U, port.line_end_us + 2U * MS);
		CHECK_INT(port.length, 7);
		CHECK_BYTES(&port.frame[1], ((const uint8_t[]){0x03, 0x02, 0x43, 0x21}), 4U);
		CHECK(port.waits <= 25U);
	}
	omnimodbus_server_close(&server);
}

/* Failures */

static void a_port_without_rts_is_not_supported(void)
{
	prepare((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS});
	port.modem_error = ENOTTY;
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(read_one(), OMNIMODBUS_ERROR_NOT_SUPPORTED);
	CHECK_EVENTS(0U, CLOSED);
	omnimodbus_client_close(&client);

	prepare((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS});
	port.modem_error = EIO;
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(read_one(), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EIO);
	omnimodbus_client_close(&client);
}

/* Whatever fails, the port must not hold the line. */
static void a_failure_releases_the_line_and_is_reported(void)
{
	const struct omnimodbus_serial_settings settings = {.mode = OMNIMODBUS_SERIAL_RTS,
							    .rts_before_ms = 1U,
							    .set_direction = switch_direction,
							    .direction_context = &port};

	begin_master(settings);
	port.sending_error = EPERM;
	CHECK_INT(read_one(), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EPERM);
	CHECK_EVENTS(0U, RECEIVING, SENDING, RECEIVING, CLOSED);
	omnimodbus_client_close(&client);

	begin_master(settings);
	port.write_error = ENXIO;
	CHECK_INT(read_one(), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, ENXIO);
	CHECK_EVENTS(0U, RECEIVING, SENDING, RECEIVING, CLOSED);
	omnimodbus_client_close(&client);

	begin_master(settings);
	port.receiving_error = EPERM;
	CHECK_INT(read_one(), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EPERM);
	/* It tries again at once, and before it closes. */
	CHECK_EVENTS(0U, RECEIVING, SENDING, WRITTEN, RECEIVING, RECEIVING, RECEIVING, CLOSED);
	omnimodbus_client_close(&client);

	/* The object is as new after that. */
	port.receiving_error = 0;
	port.count = 0U;
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(read_one(), OMNIMODBUS_OK);
	CHECK_EVENTS(0U, RECEIVING, SENDING, WRITTEN, RECEIVING);
	omnimodbus_client_close(&client);
}

/* An error does not mean that all has left. */
static void an_error_of_the_question_is_reported(void)
{
	for (unsigned int transmitter = 0U; transmitter <= 1U; transmitter++) {
		int *error = transmitter == 0U ? &port.queue_error : &port.transmitter_error;

#ifndef TIOCSERGETLSR
		if (transmitter == 1U) {
			break;
		}
#endif
		begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS});
		*error = EIO;
		CHECK_INT(read_one(), OMNIMODBUS_ERROR_SYSTEM);
		CHECK_INT(serial.transport.system_error, EIO);
		CHECK_EVENTS(0U, RTS_LOW, RTS_HIGH, WRITTEN, RTS_LOW, CLOSED);
		omnimodbus_client_close(&client);

		/* A driver that does not have the question */
		begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS});
		*error = EINVAL;
		CHECK_INT(read_one(), OMNIMODBUS_OK);
		omnimodbus_client_close(&client);
	}
}

/* Both would switch, and Linux does not pass RTS on while the driver does. */
static void a_driver_that_switches_itself_is_refused(void)
{
#ifdef __linux__
	prepare((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS});
	port.switches_itself = true;
	CHECK_INT(omnimodbus_client_open(&client, &serial.transport, NULL), OMNIMODBUS_OK);
	CHECK_INT(read_one(), OMNIMODBUS_ERROR_NOT_SUPPORTED);
	CHECK_EVENTS(0U, CLOSED);
	omnimodbus_client_close(&client);
#endif
}

static void close_while_the_port_sends_releases_the_line(void)
{
	/* During the first delay, and while the bytes leave. */
	for (unsigned int written = 0U; written <= 1U; written++) {
		uint64_t now_us;

		begin_master((struct omnimodbus_serial_settings){.mode = OMNIMODBUS_SERIAL_RTS,
								 .rts_before_ms = 5U,
								 .rts_after_ms = 5U});
		start_read();
		while (port.count < 2U + written) {
			CHECK_INT(omnimodbus_client_step(&client), OMNIMODBUS_PENDING);
			if (port.count < 2U + written) {
				wait_for_step(omnimodbus_client_deadline(&client));
			}
		}
		now_us = port.now_us;
		omnimodbus_client_close(&client);
		CHECK_INT(port.now_us, now_us);
		CHECK_INT(serial.transport.step_us, 0);
		if (written == 0U) {
			CHECK_EVENTS(0U, RTS_LOW, RTS_HIGH, RTS_LOW, CLOSED);
		} else {
			CHECK_EVENTS(0U, RTS_LOW, RTS_HIGH, WRITTEN, RTS_LOW, CLOSED);
		}
	}
}

int main(void)
{
	RUN(rts_is_high_from_before_the_first_bit_to_after_the_last);
	RUN(without_delays_only_the_transmitter_counts);
	RUN(rts_goes_low_with_the_program_if_this_frees_the_line);
	RUN(rts_waits_for_a_driver_that_starts_late);
	RUN(a_driver_may_say_too_early_that_all_has_left);
	RUN(rts_can_be_low_while_the_port_sends);
	RUN(a_function_of_the_caller_takes_the_place_of_rts);
	RUN(a_driver_may_take_the_frame_in_parts);
	RUN(the_line_may_return_the_sent_bytes);
	RUN(a_slave_switches_for_its_reply_only);
	RUN(a_port_without_rts_is_not_supported);
	RUN(a_failure_releases_the_line_and_is_reported);
	RUN(an_error_of_the_question_is_reported);
	RUN(a_driver_that_switches_itself_is_refused);
	RUN(close_while_the_port_sends_releases_the_line);
	return check_result();
}
