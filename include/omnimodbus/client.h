/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus client on a transport, such as that of tcp.h. There are two forms of the same calls:
 *   - blocking: one call for each request, which returns its result;
 *   - steps: omb_client_start(), then omb_client_step() until the result is there. A step never
 *     waits, so one thread can run many clients in its own event loop.
 *
 * One client has one open request at a time, and belongs to one thread at a time. It allocates
 * nothing. This version works on TCP; a serial line follows. The calls may change with each 0.x
 * release.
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
struct omb_client_settings {
	/* For one attempt to connect: 5000. It starts when a request needs the connection. */
	uint32_t connect_ms;
	/* From the end of the request to the first byte of its reply: 1000. The server also has this
	 * time to take the request. */
	uint32_t reply_ms;
	/* From one byte of a reply to the next: no limit. */
	uint32_t reply_gap_ms;
	/* From the first to the last byte of a reply: 5000. If late replies to earlier requests still
	 * arrive when reply_ms is over, the client reads on behind them for at most this time. */
	uint32_t whole_reply_ms;
	/* How often to send a request again that got no valid reply: 0. An exception is a valid
	 * reply. The server may have carried out a request although its reply was lost, so a repeated
	 * write can be carried out twice. The result is that of the last try. */
	uint32_t retries;
	/* Connect again when a request finds the connection closed. A request tries this once. */
	bool reconnect;
	/* Gets each frame that is sent, received or dropped, in the thread that calls the client. It
	 * must not call the same client. */
	void (*trace)(void *context, const struct omb_trace_event *event);
	void *trace_context;
};

/* The members are private. */
struct omb_client {
	struct omb_transport *transport; /* NULL: not open */
	struct omb_client_settings settings;
	int connection;
	int phase;
	enum omb_result failure; /* why there is no connection, until a request has reported it */

	uint8_t frame[OMB_TCP_FRAME_MAX]; /* the open request */
	size_t frame_length;
	size_t sent;
	uint16_t transaction; /* of the open request */
	uint16_t next_transaction;
	bool chosen; /* the caller chose the transaction of this try */
	bool raw;
	bool reconnected; /* during the open request */
	uint32_t retries_left;
	uint16_t *registers;
	uint8_t *bits;
	uint8_t *reply;
	size_t *reply_length;

	struct omb_tcp_decoder decoder;
	bool in_message; /* the decoder holds the first part of a frame */
	uint64_t message_start_us;
	uint64_t last_byte_us;
	uint64_t reply_deadline_us;
	uint64_t overtime_end_us; /* 0: the reply is not late */
	uint64_t deadline_us; /* 0: step at once */
};

/* Starts to connect and never waits; settings may be NULL for the defaults. The first request waits
 * for the connection and reports a failure. The client must be zero-initialised or closed. The
 * transport must stay in place until omb_client_close(), and serves one client.
 *
 * Returns OMB_OK, OMB_ERROR_ARGUMENT, also for the transport of a server, or OMB_ERROR_NOT_SUPPORTED
 * for a serial line. */
enum omb_result omb_client_open(struct omb_client *client, struct omb_transport *transport,
				const struct omb_client_settings *settings);

/* Closes the connection and drops an open request. Allowed at any time, also on a client that is
 * zero-initialised or closed. The client can then be opened again, on the same transport too. */
void omb_client_close(struct omb_client *client);

/* The blocking calls. Each sends one request to a unit, OMB_UNIT_TCP for a device that is connected
 * directly, and waits for the reply within the time limits of the settings. Results:
 *
 * OMB_OK: done. A read has filled the whole array; otherwise the array is unchanged.
 * 1 to 0x0B: the exception of the server. A write was not carried out, with two exceptions (APS 7):
 *     after OMB_ACKNOWLEDGE the server is still working on it, and after OMB_GATEWAY_TARGET_FAILED
 *     only the reply of the device may be missing.
 * OMB_ERROR_ARGUMENT, OMB_ERROR_BUSY: nothing was sent. The quantity or address range is not valid,
 *     a pointer is NULL, or the client is not open; or a request started with omb_client_start()
 *     is still open.
 * OMB_ERROR_TIMEOUT: a time limit has passed. If only the reply is missing, the connection stays
 *     open and its late reply is dropped. In all other cases the client closes the connection, also
 *     when the caller chose the transaction identifier of the request.
 * OMB_ERROR_CLOSED: the peer closed the connection, or it was closed before this request. Without
 *     omb_client_settings.reconnect, close and open the client to connect again.
 * OMB_ERROR_SYSTEM: a system call failed; see omb_transport.system_error.
 * Any other: the reply was wrong. After a broken TCP header, the client closes the connection.
 *
 * After every other error than OMB_ERROR_ARGUMENT and OMB_ERROR_BUSY, the server may have carried
 * out the request.
 *
 * Bits are packed with the lowest address in bit 0 of the first byte; see omb_get_bit() and
 * omb_set_bit() in convert.h. */

/* Codes 1 to 4. bits has OMB_BITS_TO_BYTES(quantity) bytes; the unused bits of the last are 0. */
enum omb_result omb_read_coils(struct omb_client *client, uint8_t unit, uint16_t address,
			       uint16_t quantity, uint8_t *bits);
enum omb_result omb_read_discrete_inputs(struct omb_client *client, uint8_t unit, uint16_t address,
					 uint16_t quantity, uint8_t *bits);
enum omb_result omb_read_holding_registers(struct omb_client *client, uint8_t unit,
					   uint16_t address, uint16_t quantity,
					   uint16_t *registers);
enum omb_result omb_read_input_registers(struct omb_client *client, uint8_t unit, uint16_t address,
					 uint16_t quantity, uint16_t *registers);

/* Codes 5, 6, 15 and 16. */
enum omb_result omb_write_coil(struct omb_client *client, uint8_t unit, uint16_t address, bool on);
enum omb_result omb_write_register(struct omb_client *client, uint8_t unit, uint16_t address,
				   uint16_t value);
enum omb_result omb_write_coils(struct omb_client *client, uint8_t unit, uint16_t address,
				uint16_t quantity, const uint8_t *bits);
enum omb_result omb_write_registers(struct omb_client *client, uint8_t unit, uint16_t address,
				    uint16_t quantity, const uint16_t *registers);

/* Code 17: the server ID, the run indicator and any additional data; how they divide depends on the
 * device (APS 6.13). size is at least OMB_PDU_MAX, so that every reply fits. */
enum omb_result omb_report_server_id(struct omb_client *client, uint8_t unit, uint8_t *data,
				     size_t size, size_t *length);

/* Code 22: the register becomes (register AND and_mask) OR (or_mask AND NOT and_mask). */
enum omb_result omb_mask_write_register(struct omb_client *client, uint8_t unit, uint16_t address,
					uint16_t and_mask, uint16_t or_mask);

/* Code 23: the server writes first and then reads. */
enum omb_result omb_write_read_registers(struct omb_client *client, uint8_t unit,
					 uint16_t write_address, uint16_t write_quantity,
					 const uint16_t *write_registers, uint16_t read_address,
					 uint16_t read_quantity, uint16_t *registers);

/* Any function code from 1 to 0x7F: a whole request PDU of 1 to OMB_PDU_MAX bytes, and the whole
 * reply PDU. reply_size is at least OMB_PDU_MAX. Only the function code of the reply is checked, and
 * an exception gives its code as the result; the caller checks the rest. */
enum omb_result omb_raw_request(struct omb_client *client, uint8_t unit, const uint8_t *request,
				size_t request_length, uint8_t *reply, size_t reply_size,
				size_t *reply_length);

/* A request for omb_client_start(). Initialise it with zeros and by member name, and set the members
 * that its function code needs. The rules are those of the blocking calls. */
struct omb_request {
	uint8_t unit;
	uint8_t function; /* enum omb_function; not used with raw */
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
	/* TCP: use this transaction identifier, not the next one. Choose one that no recent request
	 * had; otherwise a late reply to that request passes for the reply to this one. If no reply
	 * comes in time, the client closes the connection, because a later request may get the same
	 * identifier. So a retry after that needs reconnect. A retry has the next automatic one. */
	bool set_transaction;
	uint16_t transaction;
};

/* Accepts a request, but sends nothing yet. The request itself is copied; its arrays belong to the
 * client until the result is there. Returns OMB_OK, OMB_ERROR_ARGUMENT, or OMB_ERROR_BUSY while the
 * request before it is open. */
enum omb_result omb_client_start(struct omb_client *client, const struct omb_request *request);

/* Goes on with the open request, without waiting: OMB_PENDING, or its result, as for the blocking
 * calls. Without an open request, OMB_ERROR_ARGUMENT.
 *
 * Step again when the transport has something to receive or send, for which tcp.h fills the entries
 * of poll(), and at the latest at the deadline. This loop is the blocking call:
 *
 *   while ((result = omb_client_step(&client)) == OMB_PENDING) {
 *           transport->ops->wait(transport->context, omb_client_deadline(&client));
 *   }
 */
enum omb_result omb_client_step(struct omb_client *client);

/* When to step at the latest, on the clock now_us() of the transport. It may be in the past.
 * OMB_NEVER without an open request. */
uint64_t omb_client_deadline(const struct omb_client *client);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_CLIENT_H_ */
