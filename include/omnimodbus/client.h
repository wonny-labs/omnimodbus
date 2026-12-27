/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus client on a transport: a TCP client with tcp.h, or the master of a serial line with
 * serial_linux.h or serial_zephyr.h. There are two forms of the same calls:
 *   - blocking: one call for each request, which returns its result;
 *   - steps: omb_client_start(), then omb_client_step() until the result is there. A
 *     step never waits, so one thread can run many clients in its own event loop. On Zephyr,
 *     tcp.h and serial_zephyr.h each name an exception to every "never waits" of this file.
 *
 * One client has one open request at a time, and belongs to one thread at a time. It allocates
 * nothing. The calls may change with each 0.x release.
 *
 * On a serial line, the client is the only master. It keeps the line silent for 3.5 characters
 * before each request, and drops what came before it.
 *
 * Cited below: APS is "MODBUS Application Protocol Specification V1.1b3", and MSL is "MODBUS over
 * Serial Line V1.02".
 */
#ifndef OMB_CLIENT_H_
#define OMB_CLIENT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <omnimodbus/pdu.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/tcp_frame.h>
#include <omnimodbus/transport.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialise it with zeros and by member name: 0 always means the default. Times are in
 * milliseconds. */
struct omb_client_settings {
	/* TCP: for one attempt to connect: 5000. It starts when a request needs the connection. It
	 * is for all addresses of a host name together. After an address that refuses the
	 * connection, the next one is tried at once. But one that does not answer uses up the time:
	 * the request ends with OMB_ERROR_TIMEOUT, and only the next attempt begins with the next
	 * address. */
	uint32_t connect_ms;
	/* From the end of the request to the first byte of its reply: 1000. The server also has this
	 * time to take the request. On a serial line, choose it longer than the slowest device needs:
	 * a reply that comes later can pass for the reply to the next request, because RTU has no
	 * transaction identifier. It must also be longer than the RTS (request to send) delays of
	 * an RS-485 port together, or requests fail with OMB_ERROR_TIMEOUT. */
	uint32_t reply_ms;
	/* TCP: from one byte of a reply to the next: no limit. On a serial line, the transport has
	 * this limit. */
	uint32_t byte_gap_ms;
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
	/* Serial line: the highest unit of a request: 247, OMB_RTU_UNIT_MAX. A higher one, up to
	 * 255, is only for devices that use the units 248 to 255 against the specification, which
	 * reserves them (MSL 2.2). */
	uint8_t unit_max;
	/* Gets each frame that is sent, received or dropped, in the thread that calls the client. It
	 * must not call the same client. */
	void (*trace)(void *context, const struct omb_trace_event *event);
	void *trace_context;
};

/* What the client has received of a message. The members are private. */
union omb_client_input {
	struct omb_tcp_decoder decoder;  /* TCP */
	uint8_t line[OMB_RTU_FRAME_MAX]; /* serial line */
};

/* The members are private. Do not copy or move an open client: two copies would use the same
 * connection, and each would know only its own requests. */
struct omb_client {
	struct omb_transport *transport; /* NULL: not open */
	struct omb_client_settings settings;
	int connection;
	int phase;

	uint8_t frame[OMB_TCP_FRAME_MAX]; /* the open request, for TCP or for a serial line */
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

	union omb_client_input input;
	size_t line_length; /* bytes in input.line */
	bool in_message; /* input holds the first part of a frame */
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

/**
 * @brief Starts to connect, or opens the port, and never waits.
 *
 * The client must be zero-initialised or closed. The transport must stay in place until
 * omb_client_close(), and until then it serves only this client, also when the connection or port is
 * lost.
 *
 * A connection may still fail later; the first request waits for it and reports that. After such an
 * error, too, the client is open until omb_client_close().
 *
 * @param client     The client to open.
 * @param transport  A prepared transport, see tcp.h and the serial headers.
 * @param settings   May be NULL for the defaults; copied.
 * @return OMB_OK when the client is open. Otherwise:
 *
 * OMB_ERROR_ARGUMENT: the transport is not prepared, or is that of a TCP server.
 *
 * OMB_ERROR_ALREADY_OPEN: this client is open already or was not zero-initialised, or the transport
 * serves another client or a slave. The open one goes on unchanged.
 *
 * Any other: the port or the connection failed at once, for example OMB_ERROR_SYSTEM, see
 * omb_transport.system_error, or OMB_ERROR_NOT_SUPPORTED for settings that the serial driver does not
 * accept. The client is closed. With the setting reconnect, the result is OMB_OK instead of these,
 * also for an error that lasts, such as a setting that the driver does not accept: each request then
 * tries again and reports the failure.
 */
enum omb_result omb_client_open(struct omb_client *client,
				struct omb_transport *transport,
				const struct omb_client_settings *settings);

/**
 * @brief Closes the connection and drops an open request.
 *
 * If a serial line still sends it, the frame is cut off at once. Allowed at any time, also on a
 * client that is zero-initialised or closed. The client can then be opened again, on the same
 * transport too.
 *
 * @param client  The client to close.
 */
void omb_client_close(struct omb_client *client);

/**
 * @page omb_requests Rules of the request calls
 *
 * These hold for the blocking calls below, and for the requests of omb_client_start().
 *
 * Each blocking call sends one request to a unit, OMB_UNIT_TCP for a device that is connected
 * directly by TCP, and waits for the reply within the time limits of the settings.
 *
 * On a serial line, the units are 1 to 247; the setting unit_max allows more. Unit 0,
 * OMB_RTU_BROADCAST, sends a write (codes 5, 6, 15 and 16) to all slaves. Then OMB_OK says only that
 * it was sent, because no slave replies.
 *
 * Bits are packed with the lowest address in bit 0 of the first byte; see omb_get_bit() and
 * omb_set_bit() in convert.h.
 *
 * Results:
 *
 * OMB_OK: done. A read has filled the whole array; otherwise the array is unchanged.
 *
 * 1 to 0xFF: the exception of the server. For the codes that APS 7 defines, those with a name in
 * pdu.h, a write was not carried out, except for three: with OMB_SERVER_DEVICE_FAILURE, the server
 * failed while it worked on the request and may have done a part of it; with OMB_ACKNOWLEDGE, it is
 * still working on it; with OMB_GATEWAY_TARGET_FAILED, only the reply of the device may be missing.
 * For any other code, only the manual of the device tells; read the value back before you write it
 * again.
 *
 * OMB_ERROR_ARGUMENT, OMB_ERROR_NOT_OPEN, OMB_ERROR_BUSY: nothing was sent. The quantity, the
 * address range or the unit is not valid, or a pointer is NULL; the client is not open; or a request
 * started with omb_client_start() is still open.
 *
 * OMB_ERROR_TIMEOUT: a time limit has passed. If only the reply is missing, the connection or port
 * stays open. On TCP, its late reply is dropped; on a serial line, it can pass for the next one, see
 * reply_ms. The port also stays open when the line was not silent in time; then this try sent
 * nothing. In all other cases the client closes the connection or port.
 *
 * OMB_ERROR_CLOSED: the peer closed the connection, or it was closed before this request. Without
 * omb_client_settings.reconnect, close and open the client to connect again.
 *
 * OMB_ERROR_SYSTEM: a system call failed; see omb_transport.system_error. The client closes the
 * connection or port.
 *
 * OMB_ERROR_UNIT_MISMATCH: serial line: in the time for the reply, only another unit replied.
 *
 * OMB_ERROR_LINE: serial line: a character with a parity or framing error, or a wrong echo.
 *
 * Any other: the reply was wrong, or the port could not be opened. After a broken TCP header, the
 * client closes the connection.
 *
 * After a damaged or wrong reply on a serial line, the result comes at once. But the next request,
 * also a repeated one, goes out only when reply_ms of the failed one is over: until then the right
 * reply can still come, and it would pass for the next one. Keep the client open for this:
 * omb_client_close() forgets the wait.
 *
 * After every other error than OMB_ERROR_ARGUMENT, OMB_ERROR_NOT_OPEN and OMB_ERROR_BUSY, the server
 * may have carried out the request.
 */

/**
 * @brief Reads coils (function code 1).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, see @ref omb_requests.
 * @param address   The first address, from 0; address + quantity is at most 65536.
 * @param quantity  1 to OMB_READ_BITS_MAX.
 * @param bits      Gets the values: OMB_BITS_TO_BYTES(quantity) bytes; the unused bits of the
 *                  last are 0.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_read_coils(struct omb_client *client, uint8_t unit,
			       uint16_t address, uint16_t quantity, uint8_t *bits);

/**
 * @brief Reads discrete inputs (function code 2).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, see @ref omb_requests.
 * @param address   The first address, from 0; address + quantity is at most 65536.
 * @param quantity  1 to OMB_READ_BITS_MAX.
 * @param bits      Gets the values: OMB_BITS_TO_BYTES(quantity) bytes; the unused bits of the
 *                  last are 0.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_read_discrete_inputs(struct omb_client *client,
					 uint8_t unit, uint16_t address,
					 uint16_t quantity, uint8_t *bits);

/**
 * @brief Reads holding registers (function code 3).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, see @ref omb_requests.
 * @param address   The first address, from 0; address + quantity is at most 65536.
 * @param quantity  1 to OMB_READ_REGISTERS_MAX.
 * @param registers  Gets the quantity values.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_read_holding_registers(struct omb_client *client,
					   uint8_t unit, uint16_t address,
					   uint16_t quantity, uint16_t *registers);

/**
 * @brief Reads input registers (function code 4).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, see @ref omb_requests.
 * @param address   The first address, from 0; address + quantity is at most 65536.
 * @param quantity  1 to OMB_READ_REGISTERS_MAX.
 * @param registers  Gets the quantity values.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_read_input_registers(struct omb_client *client,
					 uint8_t unit, uint16_t address,
					 uint16_t quantity, uint16_t *registers);

/**
 * @brief Writes one coil (function code 5).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, or OMB_RTU_BROADCAST, see @ref omb_requests.
 * @param address   The address of the coil, from 0.
 * @param on        The new value.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_write_coil(struct omb_client *client, uint8_t unit,
			       uint16_t address, bool on);

/**
 * @brief Writes one holding register (function code 6).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, or OMB_RTU_BROADCAST, see @ref omb_requests.
 * @param address   The address of the register, from 0.
 * @param value     The new value.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_write_register(struct omb_client *client, uint8_t unit,
				   uint16_t address, uint16_t value);

/**
 * @brief Writes several coils (function code 15).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, or OMB_RTU_BROADCAST, see @ref omb_requests.
 * @param address   The first address, from 0; address + quantity is at most 65536.
 * @param quantity  1 to OMB_WRITE_BITS_MAX.
 * @param bits      The values, packed, see @ref omb_requests.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_write_coils(struct omb_client *client, uint8_t unit,
				uint16_t address, uint16_t quantity,
				const uint8_t *bits);

/**
 * @brief Writes several holding registers (function code 16).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, or OMB_RTU_BROADCAST, see @ref omb_requests.
 * @param address    The first address, from 0; address + quantity is at most 65536.
 * @param quantity   1 to OMB_WRITE_REGISTERS_MAX.
 * @param registers  The quantity values.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_write_registers(struct omb_client *client, uint8_t unit,
				    uint16_t address, uint16_t quantity,
				    const uint16_t *registers);

/**
 * @brief Asks a device for its server ID (function code 17).
 *
 * The reply holds the server ID, the run indicator and any additional data; how they divide depends
 * on the device (APS 6.13).
 *
 * @param client  An open client.
 * @param unit    The unit of the device, see @ref omb_requests.
 * @param data    Gets the bytes of the reply.
 * @param size    The size of data, at least OMB_PDU_MAX, so that every reply fits.
 * @param length  Gets the number of bytes.
 * @return The result of the request, see @ref omb_requests. data and *length are set only for OMB_OK.
 */
enum omb_result omb_report_server_id(struct omb_client *client, uint8_t unit,
				     uint8_t *data, size_t size, size_t *length);

/**
 * @brief Changes single bits of a holding register (function code 22).
 *
 * The register becomes (register AND and_mask) OR (or_mask AND NOT and_mask).
 *
 * @param client    An open client.
 * @param unit      The unit of the device, see @ref omb_requests.
 * @param address   The address of the register, from 0.
 * @param and_mask  The bits to keep.
 * @param or_mask   The values of the other bits.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_mask_write_register(struct omb_client *client,
					uint8_t unit, uint16_t address,
					uint16_t and_mask, uint16_t or_mask);

/**
 * @brief Writes and then reads holding registers in one request (function code 23).
 *
 * "Read/Write Multiple Registers" in APS 6.17: the server writes first and then reads.
 *
 * @param client           An open client.
 * @param unit             The unit of the device, see @ref omb_requests.
 * @param write_address    The first address to write, from 0.
 * @param write_quantity   1 to OMB_WRITE_READ_REGISTERS_WRITE_MAX.
 * @param write_registers  The values to write.
 * @param read_address     The first address to read, from 0.
 * @param read_quantity    1 to OMB_READ_REGISTERS_MAX.
 * @param registers        Gets the values that are read.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_write_read_registers(struct omb_client *client,
					 uint8_t unit, uint16_t write_address,
					 uint16_t write_quantity,
					 const uint16_t *write_registers,
					 uint16_t read_address,
					 uint16_t read_quantity, uint16_t *registers);

/**
 * @brief Sends any function code from 1 to 0x7F, as a whole request PDU.
 *
 * A PDU (protocol data unit) is the function code and its data, without unit and checksum. Only the
 * function code of the reply is checked, and an exception gives its code as the result; the caller
 * checks the rest. On a serial line, the reply to a code that is not public ends at a pause.
 *
 * @param client          An open client.
 * @param unit            The unit of the device, see @ref omb_requests.
 * @param request         The whole request PDU.
 * @param request_length  1 to OMB_PDU_MAX.
 * @param reply           Gets the whole reply PDU.
 * @param reply_size      At least OMB_PDU_MAX.
 * @param reply_length    Gets the length of the reply; 0 after a broadcast.
 * @return The result of the request, see @ref omb_requests.
 */
enum omb_result omb_raw_request(struct omb_client *client, uint8_t unit,
				const uint8_t *request, size_t request_length,
				uint8_t *reply, size_t reply_size,
				size_t *reply_length);

/* A request for omb_client_start(). Initialise it with zeros and by member name, and set the
 * members that its function code needs. The rules are those of the blocking calls. */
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
};

/**
 * @brief Accepts a request, but sends nothing yet.
 *
 * The request itself is copied; its arrays belong to the client until the result is there.
 *
 * @param client   An open client.
 * @param request  The request, see struct omb_request.
 * @return OMB_OK, OMB_ERROR_ARGUMENT, OMB_ERROR_NOT_OPEN, or OMB_ERROR_BUSY while the request before
 * it is open.
 */
enum omb_result omb_client_start(struct omb_client *client,
				 const struct omb_request *request);

/**
 * @brief Goes on with the open request, without waiting.
 *
 * Step again when the transport has something to receive or send, for which tcp.h and the serial
 * headers fill the entries of poll(), and at the latest at the deadline. This loop is the blocking
 * call:
 *
 * @code
 *   while ((result = omb_client_step(&client)) == OMB_PENDING) {
 *           transport->ops->wait(transport->context, omb_client_deadline(&client));
 *   }
 * @endcode
 *
 * @param client  A client with an open request.
 * @return OMB_PENDING, or the result of the request, as for the blocking calls (@ref omb_requests).
 * OMB_ERROR_NOT_OPEN when the client is not open, and OMB_ERROR_ARGUMENT when it has no open request.
 */
enum omb_result omb_client_step(struct omb_client *client);

/**
 * @brief Tells when to step at the latest, on the clock now_us() of the transport.
 *
 * @param client  The client.
 * @return The time, which may be in the past. OMB_NEVER without an open request.
 */
uint64_t omb_client_deadline(const struct omb_client *client);

/**
 * @brief Tells whether the client has a connection, or its serial port open.
 *
 * This is what the client knows, not a look at the network: it changes only in a call of the client.
 * So a connection that omb_client_open() began counts only when a request has waited for it, and one
 * that the server closed still counts until a request notices it.
 *
 * After a failed request, it tells whether the next one needs a new connection; see
 * omb_client_settings.reconnect.
 *
 * @param client  The client.
 * @return False for a client that is zero-initialised or closed.
 */
bool omb_client_is_connected(const struct omb_client *client);

#ifdef __cplusplus
}
#endif

#endif /* OMB_CLIENT_H_ */
