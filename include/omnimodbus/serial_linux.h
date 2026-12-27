/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial line of a Modbus RTU master or slave on Linux, for omb_client_open() or
 * omb_server_open(). Modbus has no login and no encryption, so everyone on the line can read
 * and change the data.
 *
 * Cited below: MSL is "MODBUS over Serial Line V1.02".
 */
#ifndef OMB_SERIAL_LINUX_H_
#define OMB_SERIAL_LINUX_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <poll.h>

#include <omnimodbus/transport.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The longest name of a device, with the zero at its end. */
#define OMB_SERIAL_DEVICE_SIZE 256U

/* The mode in which the UART is used. The library cannot find out which mode a line needs.
 *
 * The wrong choice: if nothing switches an RS-485 transceiver between sending and receiving,
 * requests end with OMB_ERROR_TIMEOUT. If the driver has no RS-485 mode, opening the port with
 * OMB_SERIAL_RS485 returns OMB_ERROR_NOT_SUPPORTED. */
enum omb_serial_mode {
	/* The ordinary UART mode: RS-232, or an RS-485 adapter that switches by itself, as most
	 * USB adapters do. The library does not touch the direction. An RS-485 mode of the driver
	 * that is already on, for example from the devicetree, stays on. */
	OMB_SERIAL_NORMAL,
	/* The RS-485 mode of the UART driver: the driver switches the transceiver with the RTS
	 * (request to send) line of the port. The best way for a transceiver on RTS, because the
	 * driver knows when the last bit has left, but many drivers cannot do this. The driver keeps
	 * this mode after the port is closed. */
	OMB_SERIAL_RS485,
	/* The library toggles RTS, or calls set_direction for a transceiver on a GPIO
	 * (general-purpose input/output pin). With RTS, only for a driver that has no RS-485 mode:
	 * the library releases the line some milliseconds after the last bit, and only if the program
	 * steps at the deadline. Until then it hears no reply, so a device that answers faster is not
	 * understood. Linux can also raise RTS for a moment when it opens the port. Not supported
	 * while the RS-485 mode of the driver is on, which OMB_SERIAL_RS485 leaves behind. */
	OMB_SERIAL_RTS,
};

/* The level of RTS while an RS-485 port sends. High means that RTS is active (TIOCM_RTS). */
enum omb_rts_level {
	OMB_RTS_UNCHANGED, /* as the driver has it, for example from the devicetree, or else high.
	                    * With OMB_SERIAL_RTS always high */
	OMB_RTS_HIGH,
	/* With OMB_SERIAL_RTS, this switches HUPCL of the port off, and it stays off after
	 * the port is closed. Otherwise RTS would go low then, and the port would hold the line. */
	OMB_RTS_LOW,
};

/* Initialise it with zeros and by member name: 0 always means the default. All devices on the line
 * need the same baud rate, parity and stop bits. There are always 8 data bits. */
struct omb_serial_settings {
	uint32_t baud;          /* 19200; any rate that the driver accepts */
	enum omb_parity parity; /* even */
	uint8_t stop_bits;      /* 1 or 2: 1. Without parity, the specification asks for 2 */
	enum omb_serial_mode mode; /* OMB_SERIAL_NORMAL */

	/* Only for OMB_SERIAL_RS485 and OMB_SERIAL_RTS. The delays are between the
	 * switch of RTS and the first bit, and between the last bit and the switch back: 0 keeps
	 * those that the driver has. A driver that shortens a delay is not supported, because the
	 * end of a request could be cut off. With OMB_SERIAL_RTS, 0 is no delay, and a delay
	 * can take some milliseconds more. If the driver cannot tell when the transmitter is empty,
	 * as with some USB adapters, set rts_after_ms so that the last characters are not cut
	 * off. */
	enum omb_rts_level rts_on_send;
	uint32_t rts_before_ms;
	uint32_t rts_after_ms;
	/* Only for OMB_SERIAL_RTS: switches the transceiver in place of RTS, for example
	 * with a GPIO. sending is true before the port sends. It is false after that, when the port
	 * opens, and when it closes while it sends. Returns 0, or an errno value, which ends the
	 * request or the server with OMB_ERROR_SYSTEM. If it cannot switch to receiving, it is
	 * called again at once and when the port closes. If that fails too, the library can do no
	 * more: the program must release the line. It must not wait, and must not call the client
	 * or server. rts_on_send has then no effect. */
	int (*set_direction)(void *context, bool sending);
	void *direction_context;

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
	 * If this does not fit the line, requests of a master fail with OMB_ERROR_LINE, or
	 * with OMB_ERROR_TIMEOUT for codes 5 and 6; without it, an echo can pass for the
	 * reply to these two. A slave with this on a line without echo can drop a request that
	 * follows its reply at once. Without this on a line with echo, a slave takes its own reply
	 * to code 5, 6 or 22 for a new request, and writes and replies again for ever. */
	bool local_echo;
	/* The line passes bytes on faster than the baud rate: a simulator, two pseudo terminals that
	 * socat joins, or a device with a USB port of its own (CDC ACM,
	 * the USB class for serial ports). Such a slave can answer
	 * before the request would have left a real port, and without this, a master drops the
	 * reply and the request fails with OMB_ERROR_TIMEOUT. With this, only the driver says
	 * when the request has left.
	 *
	 * Not for a real line: an echo that nobody expects can then pass for the reply to codes 5 and
	 * 6. So it is only for OMB_SERIAL_NORMAL. */
	bool ignores_baud;
};

/* Prepare it where it is used, and do not copy or move it after that: it has a pointer to itself.
 * The members except transport are private. */
struct omb_serial {
	struct omb_transport transport;
	char device[OMB_SERIAL_DEVICE_SIZE];
	struct omb_serial_settings settings;
	struct pollfd entry;    /* fd is -1 when the port is closed; events are what wait() waits for */
	uint64_t send_end_us;   /* when the last sent bit has left, by calculation */
	uint32_t turnaround_us; /* the RTS delays that the driver uses */
	uint8_t mark;           /* how much of the mark of a damaged character has come */

	/* OMB_SERIAL_RTS only. */
	const uint8_t *unwritten; /* the rest of the frame that send() took */
	size_t unwritten_length;
	bool driving; /* the transceiver is switched to sending */
	int failure;  /* errno value for the next receive(), or 0 */
};

/**
 * @brief Prepares a serial port; omb_client_open() for a master, or omb_server_open() for a slave,
 * opens it.
 *
 * No slave can answer before the whole request has left at the baud rate, so a master drops earlier
 * bytes. A line without real timing needs omb_serial_settings.ignores_baud.
 *
 * An open port is in exclusive use (TIOCEXCL): the system then refuses every other program, except
 * one that runs as root, because two would take bytes from each other. A program that had the port
 * open before is not noticed.
 *
 * Nothing has to be freed: the only resource is the open port, which omb_client_close() or
 * omb_server_close() closes. Do not call this function for an object that a client or server uses.
 *
 * @param serial    The object to prepare.
 * @param device    The port, such as "/dev/ttyUSB0"; copied.
 * @param settings  Copied; may be NULL for the defaults.
 * @return OMB_OK or OMB_ERROR_ARGUMENT, also for a name that is longer than OMB_SERIAL_DEVICE_SIZE
 * allows; after that, omb_client_open() and omb_server_open() refuse the object.
 *
 * The call that opens the port reports a failure:
 *
 * OMB_ERROR_SYSTEM: see serial->transport.system_error, for example ENOENT when there is no such
 * device, EACCES when the user may not use it, EBUSY when another program has it in exclusive use, or
 * ENOTTY when it is no serial port.
 *
 * OMB_ERROR_NOT_SUPPORTED: the driver does not accept the baud rate, the parity or the stop bits, or
 * cannot switch RS-485 or RTS. For an adapter that switches by itself, use OMB_SERIAL_NORMAL.
 * The pseudo terminals of Linux have no parity: use OMB_PARITY_NONE there.
 */
enum omb_result omb_serial_linux_init(struct omb_serial *serial, const char *device,
				      const struct omb_serial_settings *settings);

/**
 * @brief For an own event loop: fills the entry of poll() with what the port waits for now.
 *
 * Call it again after each step.
 *
 * @param serial   A prepared object.
 * @param entries  Gets the entry.
 * @param size     The number of entries that fit.
 * @return The number of entries, 0 or 1. If that is more than size, nothing is filled.
 */
size_t omb_serial_poll_entries(const struct omb_serial *serial,
			       struct pollfd *entries, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* OMB_SERIAL_LINUX_H_ */
