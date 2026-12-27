/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus server on a transport: a TCP server with tcp.h, which serves several clients at the same
 * time in one thread, or a slave on a serial line with serial_linux.h or serial_zephyr.h. There are
 * two forms:
 *   - blocking: omb_server_run() in a loop;
 *   - steps: omb_server_step(), which never waits, for a program with its own event loop.
 *     On Zephyr, tcp.h and serial_zephyr.h each name an exception to every "never waits" of this
 *     file.
 *
 * The data are either arrays, with omb_table_callbacks below, or come from your own
 * functions; see struct omb_server_callbacks in pdu.h.
 *
 * Modbus has no login and no encryption: everyone who reaches the server can read and write its
 * data. Use it only on a protected network or line.
 *
 * One server belongs to one thread at a time. It allocates nothing. The calls may change with each
 * 0.x release.
 *
 * Cited below: MSL is "MODBUS over Serial Line V1.02".
 */
#ifndef OMB_SERVER_H_
#define OMB_SERVER_H_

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

/* What a connection has received and not used yet. The members are private. */
union omb_server_input {
	struct omb_tcp_decoder decoder; /* TCP: one message */
	/* Serial line: the longest frame, and a short request behind it. */
	uint8_t line[OMB_RTU_FRAME_MAX + 8U];
};

/* The place for one client, or for the serial line. The members are private. */
struct omb_server_connection {
	int phase;
	struct omb_peer_address peer;
	union omb_server_input input;
	bool in_message; /* the decoder holds the first part of a frame */
	uint64_t message_start_us;
	uint64_t last_byte_us;
	uint64_t idle_since_us;
	uint8_t reply[OMB_TCP_FRAME_MAX];
	size_t reply_length;
	size_t sent;
	uint64_t deadline_us; /* OMB_NEVER: none */

	/* Serial line only. */
	size_t line_length; /* bytes in input.line */
	bool out_of_step;   /* nobody knows where a frame starts, so everything is dropped */
	uint64_t looked_us; /* everything that came before was received */
	uint64_t arrived_after_us; /* the last byte did not come before */
	uint64_t left_us;  /* the reply cannot have left before */
	uint64_t limit_us; /* when a reply must have left */
};

/* Initialise it with zeros and by member name: 0 always means the default. Times are in
 * milliseconds. All functions run in the thread that calls the server, and must not call the same
 * server. */
struct omb_server_settings {
	/* Needed: the data, and the memory for the clients. As many clients as there are connections
	 * can be connected at the same time. A serial line uses only the first one. */
	const struct omb_server_callbacks *callbacks;
	/* For the callbacks and for the four functions below. omb_table_callbacks need
	 * their struct omb_tables here; your own functions may do with NULL. */
	void *context;
	struct omb_server_connection *connections;
	size_t connection_count;

	/* Serial line, and needed there: the unit of this slave, 1 to unit_max. A TCP server answers
	 * every unit; the callbacks see which. */
	uint8_t unit;
	/* Serial line: the highest unit that this slave may have: 247, OMB_RTU_UNIT_MAX. A
	 * higher one, up to 255, is only for a line on which units from 248 to 255 are in use against
	 * the specification, which reserves them (MSL 2.2). */
	uint8_t unit_max;
	/* Serial line: how old a request may be when its reply begins, from its last byte on: 500. An
	 * older one is dropped, because a late reply would disturb the traffic of all units. If the
	 * callbacks took too long, the request is carried out and gets no reply.
	 *
	 * Linux does not tell when a byte came in. There, the time counts from the last look at the
	 * line before the byte was found, which is up to half of this time earlier. So with the
	 * default, a callback that needs more than about 200 ms can cost the reply. Choose at least
	 * twice the piece gap of the line, or good requests are dropped too.
	 *
	 * The slave does not look while it sends a reply. If the program is busy when the reply ends,
	 * the time of the reply counts for the next request too. The longest reply takes about 580 ms
	 * at 4800 baud, so there and below, a request that is in time can then be dropped. A longer
	 * time here prevents this.
	 *
	 * The age counts until the port begins to send. With RS-485, that is the switch of the
	 * direction, so the first bit of the reply comes later by the delay before it. */
	uint32_t request_age_ms;

	/* TCP: whether a new client may connect. Refuse it by its address, before anything is read from
	 * it: return false. Without this function, every client may. */
	bool (*accept)(void *context, const struct omb_peer_address *peer);
	/* TCP: a client that had a place has lost its connection, for example to put outputs in a safe
	 * state. Called once for each such client, after its connection is closed, and not for one that
	 * was refused. The address is valid only during the call. The reason:
	 *
	 * OMB_ERROR_CLOSED: the client closed the connection, or omb_server_close() did.
	 * OMB_ERROR_TIMEOUT: a time limit below has passed, or a new client got the place.
	 * OMB_ERROR_PROTOCOL_ID, OMB_ERROR_LENGTH_FIELD: the client sent a broken header.
	 * OMB_ERROR_SYSTEM: a system call failed; see omb_transport.system_error.
	 *
	 * A client that goes without a word, for example with its cable cut, is noticed only by idle_ms
	 * or by the keep-alive of the system.
	 *
	 * The function must not call this server, also not omb_server_close(). It is called outside
	 * begin and end below: if other threads use the data that it changes, it takes their lock. */
	void (*closed)(void *context, const struct omb_peer_address *peer, enum omb_result reason);
	/* Called before and after the callbacks of one request, always in pairs. The place for a lock,
	 * if other threads use the same data: no other thread then sees half of a write. */
	void (*begin)(void *context);
	void (*end)(void *context);

	/* TCP: from one byte of a request to the next: no limit. On a serial line, the transport has
	 * this limit. */
	uint32_t byte_gap_ms;
	/* TCP: from the first to the last byte of a request: 5000. */
	uint32_t whole_message_ms;
	/* To send a reply, so for a client to take all of it: 5000. The time starts with the reply,
	 * but the system also takes replies for a client that does not read, often some megabytes.
	 * Only when it takes no more is a reply late. Until then, such a client counts as idle; see
	 * the next two.
	 *
	 * On a serial line, for the driver to send the reply, in addition to the time of its bytes.
	 * Then the port is closed, and the server ends with OMB_ERROR_TIMEOUT: the driver is
	 * stuck, or the program did not step for that long after a reply began, so that nobody can
	 * tell. */
	uint32_t send_ms;
	/* TCP: close a connection that has had no request for this time: never. */
	uint32_t idle_ms;
	/* TCP: if all connections are in use, a new client gets the place of the one that has had no
	 * request for the longest time, if that was at least this time: 60000. Otherwise the new
	 * client is refused. */
	uint32_t replace_idle_ms;

	/* Gets each frame that is received, dropped or sent. The channel of the event is the index of
	 * the connection, 0 on a serial line. */
	void (*trace)(void *context, const struct omb_trace_event *event);
	void *trace_context;
};

/* The members are private. Do not copy or move an open server: two copies would use the same
 * connections. */
struct omb_server {
	struct omb_transport *transport; /* NULL: not open */
	struct omb_server_settings settings;
	bool listening;
	size_t first; /* the connection with which the next step begins */
	uint32_t pause_ms;        /* before it looks for new clients again; 0: no pause */
	uint64_t pause_end_us;
};

/**
 * @brief Starts to listen, or opens the serial port, and never waits.
 *
 * The server must be zero-initialised or closed. The settings are copied; what they point to, and the
 * transport, must stay in place until omb_server_close(). Until then, the transport serves only this
 * server, also when the port is lost.
 *
 * @param server     The server to open.
 * @param transport  A prepared transport, see tcp.h and the serial headers.
 * @param settings   The settings, see struct omb_server_settings.
 * @return OMB_OK; or:
 *
 * OMB_ERROR_ARGUMENT: a wrong argument, also when the transport is that of a TCP client or has fewer
 * channels than the server has connections, or when the unit for a serial line is not valid.
 *
 * OMB_ERROR_SYSTEM: for example when another program uses the TCP port, when there is no such serial
 * port, or when there are more entries than the system lets one call of poll() take; see
 * omb_transport.system_error.
 *
 * OMB_ERROR_NOT_SUPPORTED: the driver of the serial port cannot do what its settings ask for.
 *
 * After an error the server is closed, with one exception: OMB_ERROR_ALREADY_OPEN says that it is
 * open already or was not zero-initialised, or that the transport serves another server or a master.
 * The open one goes on.
 */
enum omb_result omb_server_open(struct omb_server *server,
				struct omb_transport *transport,
				const struct omb_server_settings *settings);

/**
 * @brief Closes all connections and stops listening, or closes the serial port.
 *
 * A reply that is not sent yet is lost, and one that a serial line still sends is cut off. closed()
 * is called for each connected client. Allowed at any time, also on a server that is zero-initialised
 * or closed. The server can then be opened again, on the same transport too.
 *
 * @param server  The server to close.
 */
void omb_server_close(struct omb_server *server);

/**
 * @brief Waits until there is something to do, but at most wait_ms, and then does one step.
 *
 * Call it in a loop.
 *
 * To stop the loop, set a flag of your own in a signal handler or another thread, and look at it
 * before each call: the loop then ends after at most wait_ms. On Linux, a signal handler that runs in
 * this thread during the wait also ends the wait. Do not call omb_server_close() there: a server
 * belongs to one thread.
 *
 * @param server   An open server.
 * @param wait_ms  The longest wait, in milliseconds.
 * @return The results of omb_server_step().
 */
enum omb_result omb_server_run(struct omb_server *server, uint32_t wait_ms);

/**
 * @brief Serves what has arrived, without waiting: at most one request of each client, and one new
 * client.
 *
 * Step again when the transport has something to receive or send, for which tcp.h and the serial
 * headers fill the entries of poll(), and at the latest at the deadline. On a serial line, a step
 * that comes much later than that finds requests that are too old to answer; see request_age_ms.
 *
 * @param server  An open server.
 * @return OMB_OK. A fault of a client only closes its connection, and damaged bytes on a serial line
 * are only dropped. Any other result means that the server cannot get new clients or requests any
 * more: OMB_ERROR_SYSTEM, see omb_transport.system_error; on a serial line also OMB_ERROR_TIMEOUT,
 * when a reply did not leave within send_ms, and OMB_ERROR_CLOSED in each step after such a fault; or
 * OMB_ERROR_NOT_OPEN, because the server is not open. Then close it. It can be opened again.
 */
enum omb_result omb_server_step(struct omb_server *server);

/**
 * @brief Tells when to step at the latest, on the clock now_us() of the transport.
 *
 * A slave on Linux asks for a step at least every half of request_age_ms, also on a quiet line.
 *
 * @param server  The server.
 * @return The time, which may be in the past. OMB_NEVER if only a client can give the server
 * something to do.
 */
uint64_t omb_server_deadline(const struct omb_server *server);

/**
 * @brief TCP: the address of the client on a channel.
 *
 * This is what the server knew at its last step. The address is valid until the next step, run or
 * close.
 *
 * @param server   The server.
 * @param channel  0 to connection_count - 1, as in a trace.
 * @return The address, or NULL when the channel has no client. Any other channel gives NULL, and so
 * do a serial line and a server that is not open.
 */
const struct omb_peer_address *omb_server_peer(const struct omb_server *server, size_t channel);

/* Data in arrays. The first member of the array has the address start; a request for an address
 * outside gets exception 2 (illegal data address). A table with a count of 0 does not exist: a
 * valid request for it gets exception 1 (illegal function). In both cases, a wrong quantity, such as
 * 0, gets exception 3 (illegal data value). A refused request changes nothing. */

struct omb_bit_table {
	/* Eight bits in a byte, the lowest address in bit 0 of the first byte:
	 * OMB_BITS_TO_BYTES(count) bytes. See omb_get_bit() and omb_set_bit()
	 * in convert.h. */
	uint8_t *bits;
	uint16_t start;
	uint32_t count; /* of bits */
};

struct omb_register_table {
	uint16_t *registers;
	uint16_t start;
	uint32_t count;
};

/* Initialise it with zeros and by member name. A client can write only coils and holding
 * registers. */
struct omb_tables {
	struct omb_bit_table coils;
	struct omb_bit_table discrete_inputs;
	struct omb_register_table holding_registers;
	struct omb_register_table input_registers;
};

/* The callbacks for these arrays. The context in the settings is the struct omb_tables, and
 * must not be NULL. They serve every unit, and codes 1 to 6, 15, 16, 22 and 23. To add a code, copy
 * the structure and set another member of the copy; its function gets the struct omb_tables
 * as its context, too. To serve only some units, write callbacks that look at access->unit and then
 * call these. */
extern const struct omb_server_callbacks omb_table_callbacks;

#ifdef __cplusplus
}
#endif

#endif /* OMB_SERVER_H_ */
