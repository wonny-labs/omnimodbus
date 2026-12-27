/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus client on a transport: a TCP client with tcp.h, or the master of a serial line with
 * serial_linux.h or serial_zephyr.h. There are two forms of the same calls:
 *   - blocking: one call for each request, which returns its result;
 *   - steps: omnimodbus_client_start(), then omnimodbus_client_step() until the result is there. A
 *     step never waits, so one thread can run many clients in its own event loop. On Zephyr,
 *     tcp.h and serial_zephyr.h each name an exception to every "never waits" of this file.
 *
 * One client has one open request at a time, and belongs to one thread at a time. It allocates
 * nothing. The calls may change with each 0.x release.
 *
 * On a serial line, the client is the only master. It keeps the line silent for 3.5 characters
 * before each request, and drops what came before it.
 */
#ifndef OMNIMODBUS_CLIENT_H_
#define OMNIMODBUS_CLIENT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <omnimodbus/pdu.h>
#include <omnimodbus/tcp_frame.h>
#include <omnimodbus/transport.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialise it with zeros and by member name: 0 always means the default. Times are in
 * milliseconds. */
struct omnimodbus_client_settings {
	/* TCP: for one attempt to connect: 5000. It starts when a request needs the connection. */
	uint32_t connect_ms;
	/* From the end of the request to the first byte of its reply: 1000. The server also has this
	 * time to take the request. On a serial line, choose it longer than the slowest device needs:
	 * a reply that comes later can pass for the reply to the next request, because RTU has no
	 * transaction identifier. It must also be longer than the RTS delays of an RS-485 port
	 * together, or requests fail with OMNIMODBUS_ERROR_TIMEOUT. */
	uint32_t reply_ms;
	/* TCP: from one byte of a reply to the next: no limit. On a serial line, the transport has
	 * this limit. */
	uint32_t reply_gap_ms;
	/* TCP: from the first to the last byte of a reply: 5000. */
	uint32_t whole_reply_ms;
	/* Serial line: after a broadcast, before the call returns: 100. No slave replies to a
	 * broadcast; they need this time to carry it out (MSL 2.4.1: 100 to 200 ms). */
	uint32_t broadcast_ms;
	/* How often to send a request again that got no valid reply: 0. An exception is a valid
	 * reply. The server may have carried out a request although its reply was lost, so a repeated
	 * write can be carried out twice. The result is that of the last try. After an error that
	 * closes the connection or port, a retry also needs reconnect, and a request connects again
	 * only once, however many retries it has. */
	uint32_t retries;
	/* Connect again, or open the port again, when a request finds the connection closed. A request
	 * tries this once. */
	bool reconnect;
	/* Serial line: the highest unit of a request: 247, OMNIMODBUS_RTU_UNIT_MAX. A higher one, up to
	 * 255, is only for devices that use the units 248 to 255 against the specification, which
	 * reserves them (MSL 2.2). */
	uint8_t unit_max;
	/* Gets each frame that is sent, received or dropped, in the thread that calls the client. It
	 * must not call the same client. */
	void (*trace)(void *context, const struct omnimodbus_trace_event *event);
	void *trace_context;
};

/* The members are private. */
struct omnimodbus_client {
	struct omnimodbus_transport *transport; /* NULL: not open */
	struct omnimodbus_client_settings settings;
	int connection;
	int phase;

	uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX]; /* the open request, for TCP or for a serial
	                                          * line */
	size_t frame_length;
	size_t pdu_length;
	size_t sent;
	uint16_t transaction; /* of the open request, or of the last one */
	bool raw;
	bool reconnected; /* during the open request */
	uint32_t retries_left;
	uint16_t *registers;
	uint8_t *bits;
	uint8_t *reply;
	size_t *reply_length;

	struct omnimodbus_tcp_decoder decoder; /* a serial line uses only its buffer and length */
	bool in_message; /* the decoder holds the first part of a frame */
	uint64_t message_start_us;
	uint64_t last_byte_us; /* serial line: also an own one, or when the port opened */
	uint64_t reply_deadline_us;
	uint64_t deadline_us; /* 0: step at once */

	/* Serial line only, but for the first. */
	uint64_t limit_us; /* when a phase fails that is stepped more often */
	uint64_t quiet_until_us; /* nothing is sent before, after a damaged reply */
	bool unsettled; /* more of the last bytes may still come */
	bool echo_open; /* the echo of the request has not ended */
	bool echo_wrong; /* it is damaged or not equal to the request */
	bool other_unit; /* another unit has replied to the open request */
};

/* Starts to connect, or opens the port, and never waits; settings may be NULL for the defaults. The
 * client must be zero-initialised or closed. The transport must stay in place until
 * omnimodbus_client_close(), and until then it serves only this client, also when the connection or
 * port is lost.
 *
 * Returns OMNIMODBUS_OK when the client is open. A connection may still fail later; the first request
 * waits for it and reports that. After such an error, too, the client is open until
 * omnimodbus_client_close(). Otherwise:
 *
 * OMNIMODBUS_ERROR_ARGUMENT: the transport is not prepared, is that of a TCP server or serves another
 *     client or a slave; or this client is open already. The open one goes on unchanged.
 * Any other: the port or the connection failed at once, for example OMNIMODBUS_ERROR_SYSTEM, see
 *     omnimodbus_transport.system_error, or OMNIMODBUS_ERROR_NOT_SUPPORTED for settings that the
 *     serial driver does not accept. The client is closed. With the setting reconnect, the result is
 *     OMNIMODBUS_OK instead of these, also for an error that lasts, such as a setting that the driver
 *     does not accept: each request then tries again and reports the failure. */
enum omnimodbus_result omnimodbus_client_open(struct omnimodbus_client *client,
					      struct omnimodbus_transport *transport,
					      const struct omnimodbus_client_settings *settings);

/* Closes the connection and drops an open request. If a serial line still sends it, the frame is
 * cut off at once. Allowed at any time, also on a client that is zero-initialised or closed. The
 * client can then be opened again, on the same transport too. */
void omnimodbus_client_close(struct omnimodbus_client *client);

/* The blocking calls. Each sends one request to a unit, OMNIMODBUS_UNIT_TCP for a device that is
 * connected directly by TCP, and waits for the reply within the time limits of the settings.
 *
 * On a serial line, the units are 1 to 247; the setting unit_max allows more. Unit 0,
 * OMNIMODBUS_RTU_BROADCAST, sends a write (codes 5, 6, 15 and 16) to all slaves. Then OMNIMODBUS_OK
 * says only that it was sent, because no slave replies.
 *
 * Results:
 *
 * OMNIMODBUS_OK: done. A read has filled the whole array; otherwise the array is unchanged.
 * 1 to 0xFF: the exception of the server. For the codes that APS 7 defines, those with a name in pdu.h,
 *     a write was not carried out, except for three: with OMNIMODBUS_SERVER_DEVICE_FAILURE, the
 *     server failed while it worked on the request and may have done a part of it; with
 *     OMNIMODBUS_ACKNOWLEDGE, it is still working on it; with OMNIMODBUS_GATEWAY_TARGET_FAILED, only
 *     the reply of the device may be missing. For any other code, only the manual of the device tells;
 *     read the value back before you write it again.
 * OMNIMODBUS_ERROR_ARGUMENT, OMNIMODBUS_ERROR_BUSY: nothing was sent. The quantity, the address
 *     range or the unit is not valid, a pointer is NULL, or the client is not open; or a request
 *     started with omnimodbus_client_start() is still open.
 * OMNIMODBUS_ERROR_TIMEOUT: a time limit has passed. If only the reply is missing, the connection
 *     or port stays open. On TCP, its late reply is dropped; on a serial line, it can pass for the
 *     next one, see reply_ms. The port also stays open when the line was not silent in time; then
 *     this try sent nothing. In all other cases the client closes the connection or port.
 * OMNIMODBUS_ERROR_CLOSED: the peer closed the connection, or it was closed before this request.
 *     Without omnimodbus_client_settings.reconnect, close and open the client to connect again.
 * OMNIMODBUS_ERROR_SYSTEM: a system call failed; see omnimodbus_transport.system_error. The client
 *     closes the connection or port.
 * OMNIMODBUS_ERROR_UNIT_MISMATCH: serial line: in the time for the reply, only another unit
 *     replied.
 * OMNIMODBUS_ERROR_LINE: serial line: a character with a parity or framing error, or a wrong echo.
 * Any other: the reply was wrong, or the port could not be opened. After a broken TCP header, the
 *     client closes the connection.
 *
 * After a damaged or wrong reply on a serial line, the result comes at once. But the next request,
 * also a repeated one, goes out only when reply_ms of the failed one is over: until then the right
 * reply can still come, and it would pass for the next one. Keep the client open for this:
 * omnimodbus_client_close() forgets the wait.
 *
 * After every other error than OMNIMODBUS_ERROR_ARGUMENT and OMNIMODBUS_ERROR_BUSY, the server may
 * have carried out the request.
 *
 * Bits are packed with the lowest address in bit 0 of the first byte; see omnimodbus_get_bit() and
 * omnimodbus_set_bit() in convert.h. */

/* Codes 1 to 4. bits has OMNIMODBUS_BITS_TO_BYTES(quantity) bytes; the unused bits of the last are
 * 0. */
enum omnimodbus_result omnimodbus_read_coils(struct omnimodbus_client *client, uint8_t unit,
					     uint16_t address, uint16_t quantity, uint8_t *bits);
enum omnimodbus_result omnimodbus_read_discrete_inputs(struct omnimodbus_client *client,
						       uint8_t unit, uint16_t address,
						       uint16_t quantity, uint8_t *bits);
enum omnimodbus_result omnimodbus_read_holding_registers(struct omnimodbus_client *client,
							 uint8_t unit, uint16_t address,
							 uint16_t quantity, uint16_t *registers);
enum omnimodbus_result omnimodbus_read_input_registers(struct omnimodbus_client *client,
						       uint8_t unit, uint16_t address,
						       uint16_t quantity, uint16_t *registers);

/* Codes 5, 6, 15 and 16. */
enum omnimodbus_result omnimodbus_write_coil(struct omnimodbus_client *client, uint8_t unit,
					     uint16_t address, bool on);
enum omnimodbus_result omnimodbus_write_register(struct omnimodbus_client *client, uint8_t unit,
						 uint16_t address, uint16_t value);
enum omnimodbus_result omnimodbus_write_coils(struct omnimodbus_client *client, uint8_t unit,
					      uint16_t address, uint16_t quantity,
					      const uint8_t *bits);
enum omnimodbus_result omnimodbus_write_registers(struct omnimodbus_client *client, uint8_t unit,
						  uint16_t address, uint16_t quantity,
						  const uint16_t *registers);

/* Code 17: the server ID, the run indicator and any additional data; how they divide depends on the
 * device (APS 6.13). size is at least OMNIMODBUS_PDU_MAX, so that every reply fits. */
enum omnimodbus_result omnimodbus_report_server_id(struct omnimodbus_client *client, uint8_t unit,
						   uint8_t *data, size_t size, size_t *length);

/* Code 22: the register becomes (register AND and_mask) OR (or_mask AND NOT and_mask). */
enum omnimodbus_result omnimodbus_mask_write_register(struct omnimodbus_client *client,
						      uint8_t unit, uint16_t address,
						      uint16_t and_mask, uint16_t or_mask);

/* Code 23: the server writes first and then reads. */
enum omnimodbus_result omnimodbus_write_read_registers(struct omnimodbus_client *client,
						       uint8_t unit, uint16_t write_address,
						       uint16_t write_quantity,
						       const uint16_t *write_registers,
						       uint16_t read_address,
						       uint16_t read_quantity, uint16_t *registers);

/* Any function code from 1 to 0x7F: a whole request PDU of 1 to OMNIMODBUS_PDU_MAX bytes, and the
 * whole reply PDU. reply_size is at least OMNIMODBUS_PDU_MAX. Only the function code of the reply
 * is checked, and an exception gives its code as the result; the caller checks the rest. After a
 * broadcast, *reply_length is 0. On a serial line, the reply to a code that is not public ends at a
 * pause. */
enum omnimodbus_result omnimodbus_raw_request(struct omnimodbus_client *client, uint8_t unit,
					      const uint8_t *request, size_t request_length,
					      uint8_t *reply, size_t reply_size,
					      size_t *reply_length);

/* A request for omnimodbus_client_start(). Initialise it with zeros and by member name, and set the
 * members that its function code needs. The rules are those of the blocking calls. */
struct omnimodbus_request {
	uint8_t unit;
	uint8_t function; /* enum omnimodbus_function; not used with raw */
	uint16_t address; /* for code 23, of the read */
	uint16_t quantity; /* codes 1 to 4, 15, 16, and the read of 23 */
	uint16_t write_address;          /* code 23 */
	uint16_t write_quantity;         /* code 23 */
	uint16_t and_mask;               /* code 22 */
	uint16_t or_mask;                /* code 22 */
	const uint16_t *write_registers; /* codes 6, 16, 23 */
	const uint8_t *write_bits;       /* codes 5, 15 */
	uint16_t *registers;             /* result of codes 3, 4, 23 */
	uint8_t *bits;                   /* result of codes 1, 2 */
	const uint8_t *raw; /* a whole request PDU; the fields from function to bits are not used */
	size_t raw_length;
	uint8_t *reply; /* result of a raw request and of code 17 */
	size_t reply_size;
	size_t *reply_length;
};

/* Accepts a request, but sends nothing yet. The request itself is copied; its arrays belong to the
 * client until the result is there. Returns OMNIMODBUS_OK, OMNIMODBUS_ERROR_ARGUMENT, or
 * OMNIMODBUS_ERROR_BUSY while the request before it is open. */
enum omnimodbus_result omnimodbus_client_start(struct omnimodbus_client *client,
					       const struct omnimodbus_request *request);

/* Goes on with the open request, without waiting: OMNIMODBUS_PENDING, or its result, as for the
 * blocking calls. Without an open request, OMNIMODBUS_ERROR_ARGUMENT.
 *
 * Step again when the transport has something to receive or send, for which tcp.h and the serial
 * headers fill the entries of poll(), and at the latest at the deadline. This loop is the blocking
 * call:
 *
 *   while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
 *           transport->ops->wait(transport->context, omnimodbus_client_deadline(&client));
 *   }
 */
enum omnimodbus_result omnimodbus_client_step(struct omnimodbus_client *client);

/* When to step at the latest, on the clock now_us() of the transport. It may be in the past.
 * OMNIMODBUS_NEVER without an open request. */
uint64_t omnimodbus_client_deadline(const struct omnimodbus_client *client);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_CLIENT_H_ */
