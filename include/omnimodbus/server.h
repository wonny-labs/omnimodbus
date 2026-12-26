/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A Modbus server on a transport, such as that of tcp.h. It serves several clients at the same time
 * in one thread. There are two forms:
 *   - blocking: omb_server_run() in a loop;
 *   - steps: omb_server_step(), which never waits, for a program with its own event loop.
 *
 * The data are either arrays, with omb_table_callbacks below, or come from your own functions; see
 * struct omb_server_callbacks in pdu.h.
 *
 * Modbus has no login and no encryption: everyone who reaches the server can read and write its
 * data. Use it only on a protected network.
 *
 * One server belongs to one thread at a time. It allocates nothing. This version works on TCP; a
 * serial line follows. The calls may change with each 0.x release.
 */
#ifndef OMNIMODBUS_SERVER_H_
#define OMNIMODBUS_SERVER_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <omnimodbus/pdu.h>
#include <omnimodbus/tcp_frame.h>
#include <omnimodbus/transport.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The place for one client. The members are private. */
struct omb_server_connection {
	int phase;
	struct omb_address peer;
	struct omb_tcp_decoder decoder;
	bool in_message; /* the decoder holds the first part of a frame */
	uint64_t message_start_us;
	uint64_t last_byte_us;
	uint64_t idle_since_us;
	uint8_t reply[OMB_TCP_FRAME_MAX];
	size_t reply_length;
	size_t sent;
	uint64_t deadline_us; /* OMB_NEVER: none */
};

/* Initialise it with zeros and by member name: 0 always means the default. Times are in
 * milliseconds. All functions run in the thread that calls the server, and must not call the same
 * server. */
struct omb_server_settings {
	/* Needed: the data, and the memory for the clients. As many clients as there are connections
	 * can be connected at the same time. */
	const struct omb_server_callbacks *callbacks;
	/* For the callbacks and for the three functions below. omb_table_callbacks need their struct
	 * omb_tables here; your own functions may do with NULL. */
	void *context;
	struct omb_server_connection *connections;
	size_t connection_count;

	/* Whether a new client may connect. Refuse it by its address, before anything is read from
	 * it: return false. Without this function, every client may. */
	bool (*accept)(void *context, const struct omb_address *peer);
	/* Called before and after the callbacks of one request, always in pairs. The place for a lock,
	 * if other threads use the same data: no other thread then sees half of a write. */
	void (*begin)(void *context);
	void (*end)(void *context);

	/* From one byte of a request to the next: no limit. */
	uint32_t message_gap_ms;
	/* From the first to the last byte of a request: 5000. */
	uint32_t whole_message_ms;
	/* For a client to take a whole reply: 5000. The time starts with the reply, but the system also
	 * takes replies for a client that does not read, often some megabytes. Only when it takes no
	 * more is a reply late. Until then, such a client counts as idle; see the next two. */
	uint32_t reply_ms;
	/* Close a connection that has had no request for this time: never. */
	uint32_t idle_ms;
	/* If all connections are in use, a new client gets the place of the one that has had no
	 * request for the longest time, if that was at least this time: 60000. Otherwise the new
	 * client is refused. */
	uint32_t replace_idle_ms;

	/* Gets each frame that is received, dropped or sent. The channel of the event is the index of
	 * the connection. */
	void (*trace)(void *context, const struct omb_trace_event *event);
	void *trace_context;
};

/* The members are private. */
struct omb_server {
	struct omb_transport *transport; /* NULL: not open */
	struct omb_server_settings settings;
	bool listening;
	size_t first; /* the connection with which the next step begins */
	uint32_t pause_ms;        /* before it looks for new clients again; 0: no pause */
	uint64_t pause_end_us;
};

/* Starts to listen, and never waits. The server must be zero-initialised or closed. The settings are
 * copied; what they point to, and the transport, must stay in place until omb_server_close(). A
 * transport serves one server.
 *
 * Returns OMB_OK; OMB_ERROR_ARGUMENT, also when the transport is that of a client or has fewer
 * channels than the server has connections; OMB_ERROR_NOT_SUPPORTED for a serial line; or
 * OMB_ERROR_SYSTEM, for example when another program uses the port, or when there are more slots
 * than the system lets one call of poll() take; see omb_transport.system_error. After an error the
 * server is closed, with one exception: if it, or another server on this transport, is open already,
 * the result is OMB_ERROR_ARGUMENT and the open one goes on. */
enum omb_result omb_server_open(struct omb_server *server, struct omb_transport *transport,
				const struct omb_server_settings *settings);

/* Closes all connections and stops listening. A reply that is not sent yet is lost. Allowed at any
 * time, also on a server that is zero-initialised or closed. The server can then be opened again, on
 * the same transport too. */
void omb_server_close(struct omb_server *server);

/* Waits until there is something to do, but at most wait_ms, and then does one step. Call it in a
 * loop. The results are those of omb_server_step(). */
enum omb_result omb_server_run(struct omb_server *server, uint32_t wait_ms);

/* Serves what has arrived, without waiting: at most one request of each client, and one new client.
 *
 * Returns OMB_OK. A fault of a client only closes its connection. Any other result means that the
 * server cannot get new clients any more: OMB_ERROR_SYSTEM, see omb_transport.system_error; or
 * OMB_ERROR_ARGUMENT, because the server is not open. Then close it.
 *
 * Step again when the transport has something to receive or send, for which tcp.h fills the entries
 * of poll(), and at the latest at the deadline. */
enum omb_result omb_server_step(struct omb_server *server);

/* When to step at the latest, on the clock now_us() of the transport. It may be in the past.
 * OMB_NEVER if only a client can give the server something to do. */
uint64_t omb_server_deadline(const struct omb_server *server);

/* Data in arrays. The first member of the array has the address start; a request for an address
 * outside gets exception 2 (illegal data address). A table with a count of 0 does not exist: a
 * valid request for it gets exception 1 (illegal function). In both cases, a wrong quantity, such as
 * 0, gets exception 3 (illegal data value). A refused request changes nothing. */

struct omb_bit_table {
	/* Eight bits in a byte, the lowest address in bit 0 of the first byte: OMB_BITS_TO_BYTES(count)
	 * bytes. See omb_get_bit() and omb_set_bit() in convert.h. */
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

/* The callbacks for these arrays. The context in the settings is the struct omb_tables, and must not
 * be NULL. They serve every unit, and codes 1 to 6, 15, 16, 22 and 23. To add a code, copy the
 * structure and set another member of the copy; its function gets the struct omb_tables as its
 * context, too. */
extern const struct omb_server_callbacks omb_table_callbacks;

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_SERVER_H_ */
