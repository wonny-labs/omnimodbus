/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial line of a Modbus RTU master or slave on Linux, for omb_client_open() or
 * omb_server_open(). Modbus has no login and no encryption, so everyone on the line can read and
 * change the data.
 */
#ifndef OMNIMODBUS_SERIAL_LINUX_H_
#define OMNIMODBUS_SERIAL_LINUX_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <poll.h>

#include <omnimodbus/transport.h>

#ifdef __cplusplus
extern "C" {
#endif

enum omb_parity {
	OMB_PARITY_EVEN, /* the default of the specification (MSL 2.5.1) */
	OMB_PARITY_ODD,
	OMB_PARITY_NONE,
};

/* Who switches an RS-485 transceiver between sending and receiving. */
enum omb_serial_mode {
	/* Nobody: RS-232, or an adapter that switches by itself, as most USB adapters do. */
	OMB_SERIAL_RS232,
	/* The driver of the port, with its RTS line. Many drivers cannot do this. The mode stays set
	 * after the port is closed. */
	OMB_SERIAL_RS485,
};

/* The level of RTS while an RS-485 port sends. */
enum omb_rts_level {
	OMB_RTS_UNCHANGED, /* as the driver has it, for example from the devicetree, or else high */
	OMB_RTS_HIGH,
	OMB_RTS_LOW,
};

/* Initialise it with zeros and by member name: 0 always means the default. All devices on the line
 * need the same baud rate, parity and stop bits. There are always 8 data bits. */
struct omb_serial_settings {
	uint32_t baud;          /* 19200; any rate that the driver accepts */
	enum omb_parity parity; /* even */
	uint8_t stop_bits;      /* 1 or 2: 1. Without parity, the specification asks for 2 */
	enum omb_serial_mode mode;

	/* Only for OMB_SERIAL_RS485. The delays are between the switch of RTS and the first bit, and
	 * between the last bit and the switch back: 0 keeps those that the driver has. A driver that
	 * shortens a delay is not supported, because the end of a request could be cut off. */
	enum omb_rts_level rts_on_send;
	uint32_t rts_before_ms;
	uint32_t rts_after_ms;

	/* The silence that ends a frame: 3.5 characters, or 1750 above 19200 baud (MSL 2.5.1.1). A
	 * shorter time has no effect. */
	uint32_t silence_us;
	/* The longest delay that the adapter or driver adds inside a frame: 20. Common USB adapters
	 * hold bytes back for up to 16 ms. After such a pause, a request or reply that is not complete
	 * is damaged. A time that is shorter than the silence has no effect. */
	uint32_t piece_gap_ms;
	/* The line returns the sent bytes, as some RS-485 circuits do. Client and server then compare
	 * and drop them.
	 *
	 * If this does not fit the line, requests of a master fail with OMB_ERROR_LINE, or with
	 * OMB_ERROR_TIMEOUT for codes 5 and 6; without it, an echo can pass for the reply to these two.
	 * A slave with this on a line without echo can drop a request that follows its reply at once.
	 * Without this on a line with echo, a slave takes its own reply to code 5, 6 or 22 for a new
	 * request, and writes and replies again for ever. */
	bool local_echo;
};

/* The object must stay in place while a client or server uses it. The members except transport are
 * private. */
struct omb_serial {
	struct omb_transport transport;
	const char *device;
	struct omb_serial_settings settings;
	struct pollfd entry;    /* fd is -1 when the port is closed; events are what wait() waits for */
	uint64_t send_end_us;   /* when the last sent bit has left, by calculation */
	uint32_t turnaround_us; /* the RTS delays that the driver uses */
	uint8_t mark;           /* how much of the mark of a damaged character has come */
};

/* Prepares a serial port, such as "/dev/ttyUSB0". For a master, omb_client_open() starts to open it,
 * and the first request reports a failure. For a slave, omb_server_open() opens it and reports a
 * failure:
 *
 * OMB_ERROR_SYSTEM: see serial->transport.system_error, for example ENOENT when there is no such
 *     device, EACCES when the user may not use it, or ENOTTY when it is no serial port.
 * OMB_ERROR_NOT_SUPPORTED: the driver does not accept the baud rate, the parity or the stop bits, or
 *     cannot switch RS-485. For an adapter that switches by itself, use OMB_SERIAL_RS232. The pseudo
 *     terminals of Linux have no parity: use OMB_PARITY_NONE there.
 *
 * No slave can answer before the whole request has left at the baud rate, so a master drops earlier
 * bytes. A pseudo terminal or another line without real timing must not answer faster, or requests
 * fail with OMB_ERROR_TIMEOUT; a high baud rate helps there. This also holds for the slave of this
 * library, which answers after the silence. tests/pty_pair.c joins two pseudo terminals to a line with
 * the time of a real one.
 *
 * device and serial must stay in place as long as a client or server uses them; the settings are
 * copied, and may be NULL for the defaults. The library does not notice another program on the same
 * port, which would take bytes away.
 *
 * Returns OMB_OK or OMB_ERROR_ARGUMENT; after that, omb_client_open() and omb_server_open() refuse the
 * object. Nothing has to be freed: the only resource is the open port, which omb_client_close() or
 * omb_server_close() closes. Do not call this function for an object that a client or server uses. */
enum omb_result omb_serial_linux(struct omb_serial *serial, const char *device,
				 const struct omb_serial_settings *settings);

/* For an own event loop: fills the entry of poll() with what the port waits for now, and returns the
 * number of entries, 0 or 1. If that is more than size, nothing is filled. Call it again after each
 * step. */
size_t omb_serial_poll_entries(const struct omb_serial *serial, struct pollfd *entries, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_SERIAL_LINUX_H_ */
