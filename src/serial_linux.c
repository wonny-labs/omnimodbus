/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial transport on the terminal interface of POSIX, with RS-485 and other baud rates on Linux;
 * the headers state the contract. No call waits, because the port is non-blocking and is never
 * drained.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE /* the baud rates above 38400 */
#endif

#include "system_clock.h"
#include "serial_linux_baud.h"
#include <omnimodbus/serial_linux.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/serial.h>
#endif

#define NO_PORT           (-1)
#define DEFAULT_BAUD      19200U
#define DEFAULT_GAP_MS    20U
#define FIXED_SILENCE_US  1750U /* above 19200 baud (MSL 2.5.1.1) */
#define FIXED_ABOVE_BAUD  19200U
#define MARK              0xFFU /* begins the mark of a damaged character */

static enum omnimodbus_result system_error(struct omnimodbus_serial *serial, int error)
{
	serial->transport.system_error = error;
	return OMNIMODBUS_ERROR_SYSTEM;
}

/* Whether a call failed because the driver does not have it. */
static bool driver_lacks(int error)
{
	return error == ENOTTY || error == EINVAL || error == ENOSYS || error == ENOTSUP ||
	       error == EOPNOTSUPP;
}

/* For a call that sets up the port. */
static enum omnimodbus_result setup_error(struct omnimodbus_serial *serial, int error)
{
	return driver_lacks(error) ? OMNIMODBUS_ERROR_NOT_SUPPORTED : system_error(serial, error);
}

/* Whether the library switches the direction itself. */
static bool switches(const struct omnimodbus_serial *serial)
{
	return serial->settings.mode == OMNIMODBUS_SERIAL_RTS;
}

/* The name of a baud rate, or B0 if it has none. */
static speed_t speed_of(uint32_t baud)
{
	static const struct {
		uint32_t baud;
		speed_t speed;
	} speeds[] = {
		{1200U, B1200},     {2400U, B2400},   {4800U, B4800},
		{9600U, B9600},     {19200U, B19200}, {38400U, B38400},
#ifdef B57600
		{57600U, B57600},
#endif
#ifdef B115200
		{115200U, B115200},
#endif
	};

	for (size_t i = 0U; i < sizeof(speeds) / sizeof(speeds[0]); i++) {
		if (speeds[i].baud == baud) {
			return speeds[i].speed;
		}
	}
	return B0;
}

static enum omnimodbus_result set_line(struct omnimodbus_serial *serial)
{
	tcflag_t checked = CSIZE | PARENB | PARODD | CSTOPB;
	const speed_t named = speed_of(serial->settings.baud);
	/* A rate without a name comes later; B0 would hang up. */
	const speed_t speed = named != B0 ? named : B19200;
	const int descriptor = serial->entry.fd;
	struct termios wanted;
	struct termios found;
	int error;

	/* Fails for a file that is no terminal. */
	if (tcgetattr(descriptor, &wanted) != 0) {
		return system_error(serial, errno);
	}
	/* HUPCL makes RTS low when the port closes or the program ends. If the library switches with
	 * RTS, this must free the line, and never hold it. */
	if (switches(serial) && serial->settings.set_direction == NULL) {
		if (serial->settings.rts_on_send == OMNIMODBUS_RTS_LOW) {
			wanted.c_cflag &= ~(tcflag_t)HUPCL;
			checked |= HUPCL;
		} else {
			wanted.c_cflag |= HUPCL;
		}
	}
	/* No flow control, and no modem lines but the one that hangs up. */
	wanted.c_cflag = (wanted.c_cflag & HUPCL) | CREAD | CLOCAL | CS8;
	if (serial->settings.parity != OMNIMODBUS_PARITY_NONE) {
		wanted.c_cflag |= PARENB;
	}
	if (serial->settings.parity == OMNIMODBUS_PARITY_ODD) {
		wanted.c_cflag |= PARODD;
	}
	if (serial->settings.stop_bits == 2U) {
		wanted.c_cflag |= CSTOPB;
	}
	/* Raw bytes, but damaged characters are marked; receive() takes the marks out. */
	wanted.c_iflag = INPCK | PARMRK;
	wanted.c_oflag = 0;
	wanted.c_lflag = 0;
	wanted.c_cc[VMIN] = 1;
	wanted.c_cc[VTIME] = 0;
	if (cfsetispeed(&wanted, speed) != 0 || cfsetospeed(&wanted, speed) != 0 ||
	    tcsetattr(descriptor, TCSANOW, &wanted) != 0) {
		return setup_error(serial, errno);
	}
	/* The call succeeds if the driver took any of the settings (POSIX, tcsetattr). */
	if (tcgetattr(descriptor, &found) != 0) {
		return system_error(serial, errno);
	}
	if ((found.c_cflag & checked) != (wanted.c_cflag & checked) ||
	    cfgetispeed(&found) != speed || cfgetospeed(&found) != speed) {
		return OMNIMODBUS_ERROR_NOT_SUPPORTED;
	}
	error = named != B0 ? 0 : omnimodbus_serial_set_baud(descriptor, serial->settings.baud);
	return error != 0 ? setup_error(serial, error) : OMNIMODBUS_OK;
}

#ifdef __linux__
/* Lets the driver switch the transceiver; see serial-rs485 in the documentation of the kernel. */
static enum omnimodbus_result set_rs485(struct omnimodbus_serial *serial)
{
	const struct omnimodbus_serial_settings *settings = &serial->settings;
	const uint32_t levels = SER_RS485_RTS_ON_SEND | SER_RS485_RTS_AFTER_SEND;
	const int descriptor = serial->entry.fd;
	struct serial_rs485 before;
	struct serial_rs485 wanted;
	struct serial_rs485 found;
	uint64_t turnaround_us;

	if (ioctl(descriptor, TIOCGRS485, &before) != 0) {
		return setup_error(serial, errno);
	}
	wanted = before;
	wanted.flags |= SER_RS485_ENABLED;
	if (settings->rts_on_send != OMNIMODBUS_RTS_UNCHANGED || (wanted.flags & levels) == 0U) {
		wanted.flags &= ~levels;
		wanted.flags |= settings->rts_on_send == OMNIMODBUS_RTS_LOW
					? SER_RS485_RTS_AFTER_SEND
					: SER_RS485_RTS_ON_SEND;
	}
	wanted.flags &= ~(uint32_t)SER_RS485_RX_DURING_TX;
	if (settings->local_echo) {
		wanted.flags |= SER_RS485_RX_DURING_TX;
	}
	if (settings->rts_before_ms != 0U) {
		wanted.delay_rts_before_send = settings->rts_before_ms;
	}
	if (settings->rts_after_ms != 0U) {
		wanted.delay_rts_after_send = settings->rts_after_ms;
	}
	found = wanted;
	/* This also returns what the driver took. */
	if (ioctl(descriptor, TIOCSRS485, &found) != 0) {
		return setup_error(serial, errno);
	}
	if ((found.flags & SER_RS485_ENABLED) == 0U ||
	    (settings->rts_on_send != OMNIMODBUS_RTS_UNCHANGED &&
	     (found.flags & levels) != (wanted.flags & levels)) ||
	    (settings->rts_before_ms != 0U &&
	     found.delay_rts_before_send != settings->rts_before_ms) ||
	    (settings->rts_after_ms != 0U &&
	     found.delay_rts_after_send != settings->rts_after_ms)) {
		/* The mode would stay after the port is closed. */
		(void)ioctl(descriptor, TIOCSRS485, &before);
		return OMNIMODBUS_ERROR_NOT_SUPPORTED;
	}
	turnaround_us =
		((uint64_t)found.delay_rts_before_send + found.delay_rts_after_send) * 1000U;
	serial->turnaround_us = (uint32_t)(turnaround_us < UINT32_MAX ? turnaround_us : UINT32_MAX);
	return OMNIMODBUS_OK;
}
#else
static enum omnimodbus_result set_rs485(struct omnimodbus_serial *serial)
{
	(void)serial;
	return OMNIMODBUS_ERROR_NOT_SUPPORTED;
}
#endif

/* Whether the RS-485 mode of the driver is on, for example from the devicetree or a program before.
 * Linux then does not pass RTS on to the port. */
static bool driver_switches(const struct omnimodbus_serial *serial)
{
#ifdef __linux__
	struct serial_rs485 mode = {0};

	return ioctl(serial->entry.fd, TIOCGRS485, &mode) == 0 &&
	       (mode.flags & SER_RS485_ENABLED) != 0U;
#else
	(void)serial;
	return false;
#endif
}

/* Switches the transceiver to sending or to receiving. Returns 0 or an errno value. */
static int set_direction(struct omnimodbus_serial *serial, bool sending)
{
	const struct omnimodbus_serial_settings *settings = &serial->settings;
	int error = 0;

	if (settings->set_direction != NULL) {
		error = settings->set_direction(settings->direction_context, sending);
	} else {
		const bool high = sending == (settings->rts_on_send != OMNIMODBUS_RTS_LOW);
		const int rts = TIOCM_RTS;

		if (ioctl(serial->entry.fd, high ? TIOCMBIS : TIOCMBIC, &rts) != 0) {
			error = errno;
		}
	}
	/* After an error it may send all the same, and closing the port tries to end that. */
	if (sending || error == 0) {
		serial->driving = sending;
	}
	return error;
}

static enum omnimodbus_result begin_to_listen(struct omnimodbus_serial *serial)
{
	int error;

	if (driver_switches(serial)) {
		return OMNIMODBUS_ERROR_NOT_SUPPORTED;
	}
	error = set_direction(serial, false);
	if (error == 0) {
		return OMNIMODBUS_OK;
	}
	return serial->settings.set_direction != NULL ? system_error(serial, error)
						      : setup_error(serial, error);
}

static void close_port(struct omnimodbus_serial *serial)
{
	if (serial->entry.fd != NO_PORT) {
		(void)close(serial->entry.fd);
	}
	serial->entry = (struct pollfd){.fd = NO_PORT};
	serial->send_end_us = 0U;
	serial->turnaround_us = 0U;
	serial->mark = 0U;
	serial->unwritten = NULL;
	serial->unwritten_length = 0U;
	serial->driving = false;
	serial->failure = 0;
	serial->transport.step_us = 0U;
}

static enum omnimodbus_result serial_open(void *context)
{
	struct omnimodbus_serial *serial = context;
	enum omnimodbus_result result;

	if (serial->entry.fd != NO_PORT) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	/* Without O_NONBLOCK, this could wait for a modem. */
	serial->entry.fd = open(serial->device, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (serial->entry.fd < 0) {
		serial->entry.fd = NO_PORT;
		return system_error(serial, errno);
	}
	result = set_line(serial);
	if (result == OMNIMODBUS_OK && serial->settings.mode == OMNIMODBUS_SERIAL_RS485) {
		result = set_rs485(serial);
	}
	if (result == OMNIMODBUS_OK && switches(serial)) {
		result = begin_to_listen(serial);
	}
	if (result == OMNIMODBUS_OK && tcflush(serial->entry.fd, TCIFLUSH) != 0) {
		result = system_error(serial, errno);
	}
	if (result != OMNIMODBUS_OK) {
		close_port(serial);
	}
	return result;
}

/* Takes the marks of PARMRK out of the bytes, in place. A mark can begin in one call and end in
 * another. The marks are MARK 0 and the damaged character, which is dropped, and MARK MARK for a good
 * character of this value (POSIX, terminal interface 11.2.2). */
static size_t take_marks_out(struct omnimodbus_serial *serial, uint8_t *data, size_t length,
			     bool *damaged)
{
	size_t kept = 0U;

	for (size_t i = 0U; i < length; i++) {
		const uint8_t byte = data[i];

		if (serial->mark == 0U && byte == MARK) {
			serial->mark = 1U;
		} else if (serial->mark == 1U && byte == 0U) {
			serial->mark = 2U;
		} else {
			if (serial->mark == 2U) {
				*damaged = true;
			} else {
				data[kept] = byte;
				kept++;
			}
			serial->mark = 0U;
		}
	}
	return kept;
}

static enum omnimodbus_result serial_receive(void *context, size_t channel, uint8_t *data,
					     size_t size, struct omnimodbus_received *received)
{
	struct omnimodbus_serial *serial = context;

	(void)channel;
	*received = (struct omnimodbus_received){0};
	if (serial->failure != 0) {
		return system_error(serial, serial->failure);
	}
	/* Again only when all that came was a part of a mark. */
	while (received->count == 0U && !received->damaged) {
		ssize_t count;

		/* A signal says nothing about whether bytes are there, so ask again. */
		do {
			count = read(serial->entry.fd, data, size);
		} while (count < 0 && errno == EINTR);
		received->last_byte_us = system_now_us(NULL);
		if (count < 0) {
			return errno == EAGAIN ? OMNIMODBUS_OK : system_error(serial, errno);
		}
		if (count == 0) {
			/* The end of the file: the port is gone. */
			return system_error(serial, EIO);
		}
		received->count =
			take_marks_out(serial, data, (size_t)count, &received->damaged);
	}
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result write_bytes(struct omnimodbus_serial *serial, const uint8_t *data,
					  size_t length, size_t *count)
{
	/* Before the call, because it can return long after the first bytes have left. An end that is
	 * calculated too late would make the client drop the start of the reply. */
	uint64_t start_us = system_now_us(NULL) + serial->turnaround_us;
	ssize_t written = write(serial->entry.fd, data, length);

	*count = 0U;
	if (written < 0) {
		return errno == EAGAIN || errno == EINTR ? OMNIMODBUS_OK
							 : system_error(serial, errno);
	}
	*count = (size_t)written;
	if (start_us < serial->send_end_us) {
		start_us = serial->send_end_us;
	}
	serial->send_end_us = start_us + *count * (uint64_t)serial->transport.character_us;
	return OMNIMODBUS_OK;
}

/* When the library switches the direction, this only begins: it takes the whole frame, which stays
 * with the caller, and switches to sending. go_on_sending() does the rest. */
static enum omnimodbus_result serial_send(void *context, size_t channel, const uint8_t *data,
					  size_t length, size_t *count)
{
	struct omnimodbus_serial *serial = context;
	int error;

	(void)channel;
	if (!switches(serial)) {
		return write_bytes(serial, data, length, count);
	}
	*count = 0U;
	error = set_direction(serial, true);
	if (error != 0) {
		return system_error(serial, error);
	}
	serial->unwritten = data;
	serial->unwritten_length = length;
	serial->transport.step_us =
		system_now_us(NULL) + (uint64_t)serial->settings.rts_before_ms * 1000U;
	*count = length;
	return OMNIMODBUS_OK;
}

/* tcdrain() would wait. The number of unsent bytes is not enough, because it does not count those in
 * the transmitter; and the time is not enough, because the driver can start late. */
static bool has_left(const struct omnimodbus_serial *serial, int *error)
{
	int unsent = 0;

	*error = 0;
	if (system_now_us(NULL) < serial->send_end_us) {
		return false;
	}
	if (ioctl(serial->entry.fd, TIOCOUTQ, &unsent) != 0) {
		*error = driver_lacks(errno) ? 0 : errno;
		return true;
	}
	return unsent == 0;
}

/* Whether the last bit has left, for a driver that can tell. Others count as empty. */
static bool transmitter_is_empty(const struct omnimodbus_serial *serial, int *error)
{
	*error = 0;
#ifdef TIOCSERGETLSR
	int state = 0;

	if (ioctl(serial->entry.fd, TIOCSERGETLSR, &state) != 0) {
		*error = driver_lacks(errno) ? 0 : errno;
		return true;
	}
	return (state & TIOCSER_TEMT) != 0;
#else
	(void)serial;
	return true;
#endif
}

/* Ends the frame, and lets the next receive() report the error. That can be much later, so the line is
 * released now. If this fails, close() tries once more. */
static bool fail_sending(struct omnimodbus_serial *serial, int error)
{
	(void)set_direction(serial, false);
	serial->failure = error;
	serial->transport.step_us = 0U;
	return true;
}

/* Does what is due of these, and returns true after the last: wait for the first delay, write, wait
 * until the last bit has left, wait for the second delay, switch back. transport.step_us is the end of
 * a delay, or 0. Where it is 0, the caller asks again by itself. */
static bool go_on_sending(struct omnimodbus_serial *serial)
{
	uint64_t *step_us = &serial->transport.step_us;
	bool left;
	int error;

	/* The caller may ask once more after the end. */
	if (!serial->driving || serial->failure != 0) {
		return true;
	}
	if (system_now_us(NULL) < *step_us) {
		return false;
	}
	if (serial->unwritten_length > 0U) {
		size_t count;

		if (write_bytes(serial, serial->unwritten, serial->unwritten_length, &count) !=
		    OMNIMODBUS_OK) {
			return fail_sending(serial, serial->transport.system_error);
		}
		serial->unwritten += count;
		serial->unwritten_length -= count;
		/* The driver takes a whole frame at once, unless something is in its way. */
		*step_us = serial->unwritten_length > 0U ? system_now_us(NULL) + 1000U : 0U;
		return false;
	}
	left = has_left(serial, &error);
	if (left && error == 0) {
		left = transmitter_is_empty(serial, &error);
	}
	if (error != 0) {
		return fail_sending(serial, error);
	}
	if (!left) {
		/* Also after the second delay: the driver can have said too early that all has left. */
		*step_us = 0U;
		return false;
	}
	if (*step_us == 0U && serial->settings.rts_after_ms > 0U) {
		*step_us = system_now_us(NULL) + (uint64_t)serial->settings.rts_after_ms * 1000U;
		return false;
	}
	error = set_direction(serial, false);
	if (error != 0) {
		return fail_sending(serial, error);
	}
	*step_us = 0U;
	return true;
}

static bool serial_sent(void *context, size_t channel)
{
	struct omnimodbus_serial *serial = context;
	int error;

	(void)channel;
	/* Without a line to release, an error can wait: the next receive() meets it too. */
	return switches(serial) ? go_on_sending(serial) : has_left(serial, &error);
}

static void serial_want(void *context, size_t channel, unsigned int events)
{
	struct omnimodbus_serial *serial = context;

	(void)channel;
	serial->entry.events = (short)(((events & OMNIMODBUS_WANT_RECEIVE) != 0U ? POLLIN : 0) |
				       ((events & OMNIMODBUS_WANT_SEND) != 0U ? POLLOUT : 0));
}

size_t omnimodbus_serial_poll_entries(const struct omnimodbus_serial *serial,
				      struct pollfd *entries, size_t size)
{
	/* poll() reports a port that is gone also without an event, so then there is no entry. */
	if (serial->entry.fd == NO_PORT || serial->entry.events == 0) {
		return 0U;
	}
	if (size > 0U) {
		entries[0] = (struct pollfd){.fd = serial->entry.fd, .events = serial->entry.events};
	}
	return 1U;
}

/* A signal or a time beyond the range of poll() ends the wait early, which is allowed. */
static void serial_wait(void *context, uint64_t until_us)
{
	struct pollfd entry;
	nfds_t count = (nfds_t)omnimodbus_serial_poll_entries(context, &entry, 1U);

	(void)poll(&entry, count, system_poll_timeout(until_us));
}

static void serial_close(void *context, size_t channel)
{
	struct omnimodbus_serial *serial = context;

	(void)channel;
	if (serial->entry.fd != NO_PORT) {
		/* Otherwise close() can wait for the unsent bytes. */
		(void)tcflush(serial->entry.fd, TCIOFLUSH);
		if (serial->driving) {
			(void)set_direction(serial, false);
		}
	}
	close_port(serial);
}

static const struct omnimodbus_transport_ops serial_ops = {
	.now_us = system_now_us,
	.open = serial_open,
	.receive = serial_receive,
	.send = serial_send,
	.sent = serial_sent,
	.want = serial_want,
	.wait = serial_wait,
	.close = serial_close,
};

static uint32_t divide_up(uint32_t dividend, uint32_t divisor)
{
	return dividend / divisor + (dividend % divisor != 0U ? 1U : 0U);
}

static uint32_t larger(uint32_t a, uint32_t b)
{
	return a > b ? a : b;
}

static bool settings_are_valid(const struct omnimodbus_serial_settings *settings)
{
	return settings->stop_bits <= 2U &&
	       (unsigned int)settings->parity <= OMNIMODBUS_PARITY_NONE &&
	       (unsigned int)settings->mode <= OMNIMODBUS_SERIAL_RTS &&
	       (unsigned int)settings->rts_on_send <= OMNIMODBUS_RTS_LOW &&
	       (settings->set_direction == NULL || settings->mode == OMNIMODBUS_SERIAL_RTS) &&
	       settings->piece_gap_ms <= UINT32_MAX / 1000U;
}

enum omnimodbus_result omnimodbus_serial_linux(struct omnimodbus_serial *serial, const char *device,
					       const struct omnimodbus_serial_settings *settings)
{
	struct omnimodbus_transport *transport;
	uint32_t bits;
	uint32_t gap_ms;

	if (serial == NULL) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	memset(serial, 0, sizeof(*serial));
	serial->entry.fd = NO_PORT;
	if (device == NULL || device[0] == '\0' ||
	    (settings != NULL && !settings_are_valid(settings))) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	serial->device = device;
	if (settings != NULL) {
		serial->settings = *settings;
	}
	if (serial->settings.baud == 0U) {
		serial->settings.baud = DEFAULT_BAUD;
	}
	if (serial->settings.stop_bits == 0U) {
		serial->settings.stop_bits = 1U;
	}
	/* A start bit, 8 data bits, the parity bit and the stop bits. */
	bits = 9U + (serial->settings.parity != OMNIMODBUS_PARITY_NONE ? 1U : 0U) +
	       serial->settings.stop_bits;
	gap_ms = serial->settings.piece_gap_ms != 0U ? serial->settings.piece_gap_ms
						     : DEFAULT_GAP_MS;

	transport = &serial->transport;
	transport->ops = &serial_ops;
	transport->context = serial;
	transport->framing = OMNIMODBUS_FRAMING_RTU;
	transport->channel_count = 1U;
	transport->character_us = divide_up(bits * 1000000U, serial->settings.baud);
	transport->silence_us =
		larger(serial->settings.silence_us,
		       serial->settings.baud > FIXED_ABOVE_BAUD
			       ? FIXED_SILENCE_US
			       : divide_up(bits * 3500000U, serial->settings.baud));
	transport->piece_gap_us = larger(gap_ms * 1000U, transport->silence_us);
	transport->local_echo = serial->settings.local_echo;
	return OMNIMODBUS_OK;
}
