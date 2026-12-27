/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * What the serial transport does with the answers of a driver that a pseudo terminal cannot give:
 * marks of damaged characters, a full transmit buffer, settings that are refused, RS-485. The test
 * takes the source file with its system calls replaced by the functions below.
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
#include <stdbool.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/serial.h>
#include "../src/serial_linux_baud.h"
#endif

/* The driver */
static struct {
	const uint8_t *input;
	size_t input_length;
	size_t read_max;
	int read_error; /* after the input; 0: end of file */
	unsigned int interrupts; /* so many calls of read() fail with EINTR first */

	struct termios settings;
	tcflag_t dropped_flags; /* of c_cflag, which the driver does not take */
	int set_error;          /* of tcsetattr() */
	speed_t kept_speed;     /* if not 0, the driver keeps this one */
	uint32_t other_baud;    /* from omb_serial_set_baud() */
	int baud_error;

	int write_ms; /* write() takes the bytes at once, but returns so much later */
	int unsent;
	int unsent_error;
	int flushed; /* the last queue of tcflush() */
	bool exclusive; /* TIOCEXCL */
#ifdef __linux__
	struct serial_rs485 rs485;
	uint32_t rs485_refused; /* flags that the driver clears */
	uint32_t rs485_delay_max; /* the driver shortens longer delays; 0: any */
	int rs485_error;
	unsigned int rs485_calls;
#endif
} driver;

static ssize_t fake_read(int descriptor, void *data, size_t size)
{
	size_t count = driver.input_length;

	(void)descriptor;
	if (driver.interrupts > 0U) {
		driver.interrupts--;
		errno = EINTR;
		return -1;
	}
	if (count == 0U && driver.read_error != 0) {
		errno = driver.read_error;
		return -1;
	}
	count = count < size ? count : size;
	count = count < driver.read_max ? count : driver.read_max;
	if (count > 0U) {
		memcpy(data, driver.input, count);
		driver.input += count;
		driver.input_length -= count;
	}
	return (ssize_t)count;
}

static ssize_t fake_write(int descriptor, const void *data, size_t size)
{
	(void)descriptor;
	(void)data;
	(void)poll(NULL, 0, driver.write_ms);
	return (ssize_t)size;
}

static int fake_tcgetattr(int descriptor, struct termios *settings)
{
	(void)descriptor;
	*settings = driver.settings;
	return 0;
}

static int fake_tcsetattr(int descriptor, int when, const struct termios *settings)
{
	(void)descriptor;
	(void)when;
	if (driver.set_error != 0) {
		errno = driver.set_error;
		return -1;
	}
	driver.settings = *settings;
	driver.settings.c_cflag &= ~driver.dropped_flags;
	if (driver.kept_speed != 0) {
		(void)cfsetospeed(&driver.settings, driver.kept_speed);
	}
	return 0;
}

static int fake_tcflush(int descriptor, int queue)
{
	(void)descriptor;
	driver.flushed = queue;
	return 0;
}

static int fake_ioctl(int descriptor, unsigned long request, ...)
{
	va_list arguments;
	void *argument;

	(void)descriptor;
	/* These two have no argument. */
	if (request == (unsigned long)TIOCEXCL || request == (unsigned long)TIOCNXCL) {
		driver.exclusive = request == (unsigned long)TIOCEXCL;
		return 0;
	}
	va_start(arguments, request);
	argument = va_arg(arguments, void *);
	va_end(arguments);
#ifdef TIOCGEXCL
	if (request == (unsigned long)IOCTL_REQUEST(TIOCGEXCL)) {
		*(int *)argument = driver.exclusive ? 1 : 0;
		return 0;
	}
#endif
	if (request == (unsigned long)TIOCOUTQ) {
		*(int *)argument = driver.unsent;
		errno = driver.unsent_error;
		return driver.unsent_error != 0 ? -1 : 0;
	}
#ifdef __linux__
	errno = driver.rs485_error;
	if (driver.rs485_error != 0) {
		return -1;
	}
	if (request == TIOCGRS485) {
		*(struct serial_rs485 *)argument = driver.rs485;
		return 0;
	}
	if (request == TIOCSRS485) {
		driver.rs485 = *(struct serial_rs485 *)argument;
		driver.rs485.flags &= ~driver.rs485_refused;
		if (driver.rs485_delay_max != 0U &&
		    driver.rs485.delay_rts_after_send > driver.rs485_delay_max) {
			driver.rs485.delay_rts_after_send = driver.rs485_delay_max;
		}
		*(struct serial_rs485 *)argument = driver.rs485;
		driver.rs485_calls++;
		return 0;
	}
#endif
	errno = ENOTTY;
	return -1;
}

#define read(...)      fake_read(__VA_ARGS__)
#define write(...)     fake_write(__VA_ARGS__)
#define tcgetattr(...) fake_tcgetattr(__VA_ARGS__)
#define tcsetattr(...) fake_tcsetattr(__VA_ARGS__)
#define tcflush(...)   fake_tcflush(__VA_ARGS__)
#define ioctl(...)     fake_ioctl(__VA_ARGS__)
#include "../src/serial_linux.c"

/* In place of serial_linux_baud.c. */
int omb_serial_set_baud(int descriptor, uint32_t baud)
{
	(void)descriptor;
	driver.other_baud = baud;
	return driver.baud_error;
}

static struct omb_serial serial;

static enum omb_result open_with(const struct omb_serial_settings *settings)
{
	enum omb_result result;

	CHECK_INT(omb_serial_linux_init(&serial, "/dev/null", settings), OMB_OK);
	result = serial_open(&serial);
	CHECK((result == OMB_OK) == (serial.entry.fd >= 0));
	return result;
}

static void begin(void)
{
	memset(&driver, 0, sizeof(driver));
	driver.read_error = EAGAIN;
	driver.read_max = SIZE_MAX;
	/* What an earlier program may have left. */
	driver.settings.c_iflag = IXON | ICRNL | ISTRIP;
	driver.settings.c_oflag = OPOST;
	driver.settings.c_lflag = ICANON | ECHO | ISIG;
	driver.settings.c_cflag = CS7 | PARENB | PARODD | CSTOPB | HUPCL;
}

/* Settings of the port */

/* A pseudo terminal keeps this mode after the port is closed, so close must end it. */
static void no_other_program_can_open_the_port_until_it_is_closed(void)
{
	begin();
	CHECK_INT(open_with(NULL), OMB_OK);
	CHECK(driver.exclusive);
	serial_close(&serial, 0U);
	CHECK(!driver.exclusive);

	/* Also when the port opens, but does not take the settings. */
	begin();
	driver.set_error = EIO;
	CHECK_INT(open_with(NULL), OMB_ERROR_SYSTEM);
	CHECK(!driver.exclusive);
}

#ifdef TIOCGEXCL
/* The system lets root open a port that another program has reserved. */
static void the_reservation_of_another_program_stays(void)
{
	begin();
	driver.exclusive = true;
	CHECK_INT(open_with(NULL), OMB_OK);
	serial_close(&serial, 0U);
	CHECK(driver.exclusive);

	/* Also when the port does not take the settings. */
	driver.set_error = EIO;
	CHECK_INT(open_with(NULL), OMB_ERROR_SYSTEM);
	CHECK(driver.exclusive);

	/* The next time, the port is free, and the reservation is the library's own. */
	driver.set_error = 0;
	driver.exclusive = false;
	CHECK_INT(serial_open(&serial), OMB_OK);
	CHECK(driver.exclusive);
	serial_close(&serial, 0U);
	CHECK(!driver.exclusive);
}
#endif

static void the_port_is_raw_with_the_settings_of_the_caller(void)
{
	begin();
	CHECK_INT(open_with(NULL), OMB_OK);
	CHECK_INT(driver.settings.c_iflag, INPCK | PARMRK);
	CHECK_INT(driver.settings.c_oflag, 0);
	CHECK_INT(driver.settings.c_lflag, 0);
	CHECK(cfgetospeed(&driver.settings) == B19200 && cfgetispeed(&driver.settings) == B19200);
	CHECK((driver.settings.c_cflag & CSIZE) == CS8);
	CHECK((driver.settings.c_cflag & (PARENB | PARODD | CSTOPB)) == PARENB);
	CHECK((driver.settings.c_cflag & (CREAD | CLOCAL | HUPCL)) == (CREAD | CLOCAL | HUPCL));
	CHECK_INT(driver.other_baud, 0);
	CHECK_INT(driver.flushed, TCIFLUSH);
	serial_close(&serial, 0U);
	/* What is not sent is discarded, because close() could wait for it. */
	CHECK_INT(driver.flushed, TCIOFLUSH);

	begin();
	CHECK_INT(open_with(&(const struct omb_serial_settings){
			  .baud = 9600, .parity = OMB_PARITY_ODD, .stop_bits = 2U}),
		  OMB_OK);
	CHECK(cfgetospeed(&driver.settings) == B9600);
	CHECK((driver.settings.c_cflag & (PARENB | PARODD | CSTOPB)) == (PARENB | PARODD | CSTOPB));
	serial_close(&serial, 0U);

	begin();
	CHECK_INT(open_with(&(const struct omb_serial_settings){
			  .baud = 115200, .parity = OMB_PARITY_NONE}),
		  OMB_OK);
	CHECK((driver.settings.c_cflag & (PARENB | PARODD | CSTOPB)) == 0);
	serial_close(&serial, 0U);
}

static void a_rate_without_a_name_is_set_as_a_number(void)
{
	begin();
	CHECK_INT(open_with(&(const struct omb_serial_settings){.baud = 187500}),
		  OMB_OK);
	CHECK_INT(driver.other_baud, 187500);
	/* Rate 0 would hang up. */
	CHECK(cfgetospeed(&driver.settings) != B0);
	serial_close(&serial, 0U);

	begin();
	driver.baud_error = ENOTSUP;
	CHECK_INT(open_with(&(const struct omb_serial_settings){.baud = 187500}),
		  OMB_ERROR_NOT_SUPPORTED);
	driver.baud_error = EIO;
	CHECK_INT(open_with(&(const struct omb_serial_settings){.baud = 187500}),
		  OMB_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EIO);
}

/* tcsetattr() also succeeds when the driver took only a part of the settings (POSIX). */
static void settings_that_the_driver_does_not_take_are_an_error(void)
{
	static const tcflag_t flags[] = {PARENB, CSTOPB, CS8 & ~CS7};
	const struct omb_serial_settings settings = {.stop_bits = 2U};

	for (size_t i = 0U; i < sizeof(flags) / sizeof(flags[0]); i++) {
		begin();
		driver.dropped_flags = flags[i];
		CHECK_INT(open_with(&settings), OMB_ERROR_NOT_SUPPORTED);
	}
	begin();
	driver.kept_speed = B1200;
	CHECK_INT(open_with(NULL), OMB_ERROR_NOT_SUPPORTED);
	begin();
	driver.set_error = EINVAL;
	CHECK_INT(open_with(NULL), OMB_ERROR_NOT_SUPPORTED);
	driver.set_error = EIO;
	CHECK_INT(open_with(NULL), OMB_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EIO);
}

/* Received bytes */

/* Reads everything in pieces of size bytes, from a driver that gives read_max at once. */
static size_t receive_all(const uint8_t *input, size_t length, size_t size, size_t read_max,
			  uint8_t *data, bool *damaged)
{
	size_t total = 0U;

	driver.input = input;
	driver.input_length = length;
	driver.read_max = read_max;
	*damaged = false;
	for (;;) {
		struct omb_received received;

		CHECK_INT(serial_receive(&serial, 0U, &data[total], size, &received),
			  OMB_OK);
		CHECK(received.count <= size);
		total += received.count;
		*damaged = *damaged || received.damaged;
		if (received.count == 0U && !received.damaged) {
			/* Never while something is there that could be given out. */
			CHECK_INT(driver.input_length, 0);
			return total;
		}
	}
}

/* POSIX, terminal interface 11.2.2: a damaged character comes as FF 00 and itself, a break as
 * FF 00 00, and a good FF as FF FF. */
static void marks_are_taken_out_wherever_a_read_ends(void)
{
	static const uint8_t good[] = {0x41, 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x42, 0x00};
	static const uint8_t good_data[] = {0x41, 0xFF, 0x00, 0xFF, 0xFF, 0x42, 0x00};
	static const uint8_t bad[] = {0x41, 0xFF, 0x00, 0x55, 0x42, 0xFF, 0xFF, 0xFF, 0x00, 0xFF, 0x43};
	static const uint8_t bad_data[] = {0x41, 0x42, 0xFF, 0x43};
	static const uint8_t line_break[] = {0xFF, 0x00, 0x00, 0x44};

	begin();
	CHECK_INT(open_with(NULL), OMB_OK);
	for (size_t size = 1U; size <= 12U; size++) {
		for (size_t read_max = 1U; read_max <= size; read_max++) {
			uint8_t data[32];
			bool damaged;

			CHECK_INT(receive_all(good, sizeof(good), size, read_max, data, &damaged),
				  sizeof(good_data));
			CHECK_BYTES(data, good_data, sizeof(good_data));
			CHECK(!damaged);
			CHECK_INT(receive_all(bad, sizeof(bad), size, read_max, data, &damaged),
				  sizeof(bad_data));
			CHECK_BYTES(data, bad_data, sizeof(bad_data));
			CHECK(damaged);
			CHECK_INT(receive_all(line_break, sizeof(line_break), size, read_max, data,
					      &damaged),
				  1);
			CHECK_INT(data[0], 0x44);
			CHECK(damaged);
		}
	}
	serial_close(&serial, 0U);
}

static void half_a_mark_is_forgotten_when_the_port_closes(void)
{
	static const uint8_t half[] = {0xFF, 0x00};
	static const uint8_t byte[] = {0x55};
	uint8_t data[4];
	bool damaged;

	begin();
	CHECK_INT(open_with(NULL), OMB_OK);
	CHECK_INT(receive_all(half, sizeof(half), 4U, 4U, data, &damaged), 0);
	serial_close(&serial, 0U);
	CHECK_INT(serial_open(&serial), OMB_OK);
	CHECK_INT(receive_all(byte, sizeof(byte), 4U, 4U, data, &damaged), 1);
	CHECK(!damaged);
	serial_close(&serial, 0U);
}

/* A count of 0 says that nothing is there. After a signal, this could be wrong, and the client would
 * send although an old reply waits in the system. */
static void a_signal_does_not_hide_received_bytes(void)
{
	static const uint8_t byte[] = {0x55};
	struct omb_received received;
	uint8_t data[4];

	begin();
	CHECK_INT(open_with(NULL), OMB_OK);
	driver.input = byte;
	driver.input_length = sizeof(byte);
	driver.interrupts = 2U;
	CHECK_INT(serial_receive(&serial, 0U, data, sizeof(data), &received), OMB_OK);
	CHECK_INT(received.count, 1);
	driver.interrupts = 1U;
	CHECK_INT(serial_receive(&serial, 0U, data, sizeof(data), &received), OMB_OK);
	CHECK_INT(received.count, 0);
	serial_close(&serial, 0U);
}

static void a_port_that_is_gone_is_a_system_error(void)
{
	struct omb_received received;
	uint8_t data[4];

	begin();
	CHECK_INT(open_with(NULL), OMB_OK);
	CHECK_INT(serial_receive(&serial, 0U, data, sizeof(data), &received), OMB_OK);
	driver.read_error = EIO;
	CHECK_INT(serial_receive(&serial, 0U, data, sizeof(data), &received),
		  OMB_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EIO);
	/* The end of the file: the terminal has hung up. */
	serial.transport.system_error = 0;
	driver.read_error = 0;
	CHECK_INT(serial_receive(&serial, 0U, data, sizeof(data), &received),
		  OMB_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EIO);
	serial_close(&serial, 0U);
}

/* Sent bytes */

static void a_request_has_not_left_while_the_driver_holds_bytes(void)
{
	size_t count = 0U;

	begin();
	CHECK_INT(open_with(&(const struct omb_serial_settings){.baud = 4000000}),
		  OMB_OK);
	CHECK_INT(serial_send(&serial, 0U, (const uint8_t[]){1U, 2U}, 2U, &count), OMB_OK);
	CHECK_INT(count, 2);
	driver.unsent = 1;
	serial.send_end_us = 0U;
	CHECK(!serial_sent(&serial, 0U));
	driver.unsent = 0;
	CHECK(serial_sent(&serial, 0U));
	/* A driver that cannot tell: only the time counts. */
	driver.unsent = 1;
	driver.unsent_error = ENOTTY;
	CHECK(serial_sent(&serial, 0U));
	serial.send_end_us = UINT64_MAX;
	CHECK(!serial_sent(&serial, 0U));
	serial_close(&serial, 0U);
}

/* The program can lose the processor inside write(). The slave may have begun its reply by then, and
 * the client drops what comes before the end of the request. */
static void a_write_that_returns_late_does_not_move_the_end_of_the_request(void)
{
	size_t count = 0U;

	begin();
	CHECK_INT(open_with(&(const struct omb_serial_settings){.baud = 4000000}),
		  OMB_OK);
	driver.write_ms = 50;
	CHECK_INT(serial_send(&serial, 0U, (const uint8_t[]){1U, 2U}, 2U, &count), OMB_OK);
	CHECK_INT(count, 2);
	CHECK(serial_sent(&serial, 0U));
	/* What is still being sent counts all the same. */
	serial.send_end_us = UINT64_MAX / 2U;
	CHECK_INT(serial_send(&serial, 0U, (const uint8_t[]){1U, 2U}, 2U, &count), OMB_OK);
	CHECK(serial.send_end_us == UINT64_MAX / 2U + 6U);
	serial_close(&serial, 0U);
}

/* RS-485 */

/* The driver switches RTS before the first bit and after the last one. */
static void the_line_is_free_only_after_the_delays_of_rts(void)
{
	size_t count = 0U;
	uint64_t start_us;

	begin();
	CHECK_INT(open_with(&(const struct omb_serial_settings){.baud = 4000000}),
		  OMB_OK);
	serial.turnaround_us = 5000U;
	start_us = system_now_us(NULL);
	CHECK_INT(serial_send(&serial, 0U, (const uint8_t[]){1U, 2U}, 2U, &count), OMB_OK);
	/* Two characters of 3 microseconds, rounded up. */
	CHECK(serial.send_end_us >= start_us + 5000U + 6U);
	serial_close(&serial, 0U);
}

#ifdef __linux__
#define SWITCH_FLAGS (SER_RS485_RTS_ON_SEND | SER_RS485_RTS_AFTER_SEND)

static void the_driver_switches_an_rs485_line(void)
{
	struct omb_serial_settings settings = {.mode = OMB_SERIAL_RS485};

	begin();
	CHECK_INT(open_with(&settings), OMB_OK);
	CHECK_INT(driver.rs485.flags, SER_RS485_ENABLED | SER_RS485_RTS_ON_SEND);
	CHECK_INT(serial.turnaround_us, 0);
	serial_close(&serial, 0U);

	settings.rts_on_send = OMB_RTS_LOW;
	settings.rts_before_ms = 2U;
	settings.rts_after_ms = 3U;
	settings.local_echo = true;
	CHECK_INT(open_with(&settings), OMB_OK);
	CHECK_INT(driver.rs485.flags,
		  SER_RS485_ENABLED | SER_RS485_RTS_AFTER_SEND | SER_RS485_RX_DURING_TX);
	CHECK_INT(driver.rs485.delay_rts_before_send, 2);
	CHECK_INT(driver.rs485.delay_rts_after_send, 3);
	/* The line is free only after both. */
	CHECK_INT(serial.turnaround_us, 5000);
	serial_close(&serial, 0U);

	settings.rts_on_send = OMB_RTS_HIGH;
	settings.local_echo = false;
	CHECK_INT(open_with(&settings), OMB_OK);
	CHECK_INT(driver.rs485.flags, SER_RS485_ENABLED | SER_RS485_RTS_ON_SEND);
	serial_close(&serial, 0U);
}

/* Such as those from the devicetree of the board. */
static void the_driver_keeps_what_the_caller_does_not_set(void)
{
	begin();
	driver.rs485.flags = SER_RS485_RTS_AFTER_SEND | SER_RS485_TERMINATE_BUS;
	driver.rs485.delay_rts_before_send = 1U;
	CHECK_INT(open_with(&(const struct omb_serial_settings){
			  .mode = OMB_SERIAL_RS485}),
		  OMB_OK);
	CHECK_INT(driver.rs485.flags & SWITCH_FLAGS, SER_RS485_RTS_AFTER_SEND);
	CHECK((driver.rs485.flags & SER_RS485_TERMINATE_BUS) != 0U);
	CHECK_INT(serial.turnaround_us, 1000);
	serial_close(&serial, 0U);

	/* RS-232 leaves the mode alone. */
	begin();
	CHECK_INT(open_with(NULL), OMB_OK);
	CHECK_INT(driver.rs485_calls, 0);
	serial_close(&serial, 0U);
}

static void a_driver_without_rs485_is_not_supported(void)
{
	static const int errors[] = {ENOTTY, EINVAL, ENOSYS, EOPNOTSUPP};
	const struct omb_serial_settings settings = {.mode = OMB_SERIAL_RS485};

	for (size_t i = 0U; i < sizeof(errors) / sizeof(errors[0]); i++) {
		begin();
		driver.rs485_error = errors[i];
		CHECK_INT(open_with(&settings), OMB_ERROR_NOT_SUPPORTED);
	}
	begin();
	driver.rs485_error = EIO;
	CHECK_INT(open_with(&settings), OMB_ERROR_SYSTEM);
	CHECK_INT(serial.transport.system_error, EIO);
	/* The call succeeds, but the driver says that it does not switch. */
	begin();
	driver.rs485_refused = SER_RS485_ENABLED;
	CHECK_INT(open_with(&settings), OMB_ERROR_NOT_SUPPORTED);
}

/* A line that is driven with the wrong level would send all the time and hear nothing. */
static void a_driver_with_another_level_is_not_supported(void)
{
	begin();
	driver.rs485_refused = SER_RS485_RTS_AFTER_SEND;
	CHECK_INT(open_with(&(const struct omb_serial_settings){
			  .mode = OMB_SERIAL_RS485, .rts_on_send = OMB_RTS_LOW}),
		  OMB_ERROR_NOT_SUPPORTED);
}

/* A shorter delay would cut off the end of a request. */
static void a_driver_with_a_shorter_delay_is_not_supported(void)
{
	struct omb_serial_settings settings = {.mode = OMB_SERIAL_RS485,
					       .rts_after_ms = 101U};

	begin();
	driver.rs485_delay_max = 100U;
	driver.rs485.delay_rts_after_send = 7U;
	CHECK_INT(open_with(&settings), OMB_ERROR_NOT_SUPPORTED);
	/* The port is as before, and not in a mode that nobody asked for. */
	CHECK_INT(driver.rs485.flags, 0);
	CHECK_INT(driver.rs485.delay_rts_after_send, 7);
	settings.rts_after_ms = 100U;
	CHECK_INT(open_with(&settings), OMB_OK);
	serial_close(&serial, 0U);
}
#endif

int main(void)
{
	RUN(no_other_program_can_open_the_port_until_it_is_closed);
#ifdef TIOCGEXCL
	RUN(the_reservation_of_another_program_stays);
#endif
	RUN(the_port_is_raw_with_the_settings_of_the_caller);
	RUN(a_rate_without_a_name_is_set_as_a_number);
	RUN(settings_that_the_driver_does_not_take_are_an_error);
	RUN(marks_are_taken_out_wherever_a_read_ends);
	RUN(half_a_mark_is_forgotten_when_the_port_closes);
	RUN(a_signal_does_not_hide_received_bytes);
	RUN(a_port_that_is_gone_is_a_system_error);
	RUN(a_request_has_not_left_while_the_driver_holds_bytes);
	RUN(a_write_that_returns_late_does_not_move_the_end_of_the_request);
	RUN(the_line_is_free_only_after_the_delays_of_rts);
#ifdef __linux__
	RUN(the_driver_switches_an_rs485_line);
	RUN(the_driver_keeps_what_the_caller_does_not_set);
	RUN(a_driver_without_rs485_is_not_supported);
	RUN(a_driver_with_another_level_is_not_supported);
	RUN(a_driver_with_a_shorter_delay_is_not_supported);
#endif
	return check_result();
}
