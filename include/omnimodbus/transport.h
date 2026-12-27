/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * How a client or server reaches its connection or serial line. tcp.h, serial_linux.h and
 * serial_zephyr.h supply such transports. Implement this interface only to use another system or
 * medium; every call of client.h and server.h then works on it. It may change with each 0.x release.
 *
 * Cited below: MSL is "MODBUS over Serial Line V1.02".
 */
#ifndef OMB_TRANSPORT_H_
#define OMB_TRANSPORT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <omnimodbus/pdu.h>

#ifdef __cplusplus
extern "C" {
#endif

enum omb_framing {
	OMB_FRAMING_TCP,
	OMB_FRAMING_RTU,
};

/* For the settings of a serial line. */
enum omb_parity {
	OMB_PARITY_EVEN, /* the default of the specification (MSL 2.5.1) */
	OMB_PARITY_ODD,
	OMB_PARITY_NONE,
};

/* A time that never comes: wait without a limit. */
#define OMB_NEVER UINT64_MAX

/* Events for omb_transport_ops.want(). */
#define OMB_WANT_RECEIVE 0x01U /* received bytes or the end of the connection */
#define OMB_WANT_SEND    0x02U /* send() would take bytes */

/* The channel of a TCP server for new clients. Only want() and close() get it:
 * OMB_WANT_RECEIVE waits for a new client, and close() stops listening. */
#define OMB_LISTENER SIZE_MAX

struct omb_received {
	size_t count; /* may be 0 */
	/* When the last of these bytes came in. If more bytes wait because size was too small, the
	 * transport may give the time of the newest byte that it holds. */
	uint64_t last_byte_us;
	bool damaged; /* serial line: parity, framing or overrun error in these bytes */
};

/* The functions of a transport. Only wait() waits; every other one returns at once.
 * On Zephyr, tcp.h and serial_zephyr.h each name an exception.
 *
 * A channel is one connection. A client and a serial line use channel 0; a TCP server uses the
 * channels from 0 to channel_count - 1, and OMB_LISTENER. All times are microseconds of one
 * clock that never goes back.
 *
 * A function that returns OMB_ERROR_SYSTEM stores the reason in
 * omb_transport.system_error. */
struct omb_transport_ops {
	uint64_t (*now_us)(void *context);
	/* Starts to open, or continues: OMB_PENDING while it goes on. For a TCP server, this
	 * starts to listen. OMB_ERROR_ALREADY_OPEN, for every transport: it is open already, and
	 * nothing changes. After any other error, and after close(), the next call starts again. */
	enum omb_result (*open)(void *context);

	/* TCP server only; NULL otherwise. accept() takes one new client from the system and tells
	 * its address. Then exactly one of the other two follows: assign() makes the client the
	 * connection of a closed channel, and reject() closes it.
	 *
	 * The other results of accept(): OMB_PENDING when there is no new client, also when
	 * one gave up in the meantime. OMB_ERROR_BUSY when the system has no descriptor or
	 * memory for it now; the server then asks again after a pause. Any other error when no
	 * client can come any more. */
	enum omb_result (*accept)(void *context, struct omb_peer_address *peer);
	void (*assign)(void *context, size_t channel);
	void (*reject)(void *context);

	/* Stores up to size bytes, at least 1. OMB_OK with a count of 0: nothing is there
	 * now. OMB_ERROR_CLOSED: the peer closed, and all bytes before that were given out.
	 * OMB_ERROR_SYSTEM: the port or socket is gone. Damaged bytes are neither. */
	enum omb_result (*receive)(void *context, size_t channel, uint8_t *data, size_t size,
				   struct omb_received *received);
	/* Takes the first *count bytes, may be 0. The caller keeps them unchanged until sent() is
	 * true. The errors are those of receive(). */
	enum omb_result (*send)(void *context, size_t channel, const uint8_t *data,
				size_t length, size_t *count);
	/* TCP: always true. Serial line: the last stop bit has left and the line is released. This
	 * may depend on the time only: the caller asks again, and needs no event for it. So a transport
	 * can also do its own work here, such as sending what send() took, at the time in
	 * omb_transport.step_us. When this work fails, it returns true, and the next receive()
	 * reports the error. */
	bool (*sent)(void *context, size_t channel);

	/* What wait() waits for, until the next call: OMB_WANT_RECEIVE,
	 * OMB_WANT_SEND, both or 0. While open() is pending, any value but 0 means what the
	 * transport needs to open. With 0, as at the start and after close(), nothing ends the wait
	 * but its time, not even a closed connection. The channel may be closed at the time of the
	 * call. */
	void (*want)(void *context, size_t channel, unsigned int events);
	/* Waits until a wanted event is there or the time has come. It may return earlier. */
	void (*wait)(void *context, uint64_t until_us);
	/* Bytes that are not sent yet are lost. Allowed on a closed channel. */
	void (*close)(void *context, size_t channel);
};

/* Initialise it with zeros and by member name, because a later release can add members. */
struct omb_transport {
	const struct omb_transport_ops *ops;
	void *context; /* for the functions above */
	enum omb_framing framing;
	size_t channel_count;  /* TCP server: how many clients can be connected at the same time */
	bool knows_arrival;    /* last_byte_us is exact, not the time of the call */
	/* RTU: one character, rounded up. Says when to ask sent() first; 0: at once, for a line that
	 * is faster than its baud rate. */
	uint32_t character_us;
	uint32_t silence_us;   /* RTU: 3.5 characters (MSL 2.5.1.1) */
	/* RTU: the longest delay that the system adds inside a frame, and at least silence_us. */
	uint32_t piece_gap_us;
	bool local_echo;  /* RTU: the line returns the sent bytes */
	bool in_use;      /* private: a client or server has it open and has not closed it yet */
	int system_error; /* errno value behind the last OMB_ERROR_SYSTEM */
	/* When the transport itself needs the next step of the client or server at the latest, for
	 * example to switch the direction of a line. 0: never. The transport may change it in every
	 * call. */
	uint64_t step_us;
};

/**
 * @brief For an own event loop: the time from now until until_us as the time-out of poll(), or of
 * zsock_poll() on Zephyr.
 *
 * A time beyond the range of int gives INT_MAX; step after poll() as always, and ask again.
 *
 * @param transport  A prepared transport.
 * @param until_us   The result of omb_client_deadline() or omb_server_deadline(), or the earliest of
 *                   several times on the clock now_us() of the transport.
 * @return Milliseconds: -1, no limit, for OMB_NEVER; 0 for a time that has come. A part of a
 * millisecond counts as a whole one, so that the loop does not spin.
 */
int omb_poll_timeout(const struct omb_transport *transport, uint64_t until_us);

/* One sent or received frame, for a trace. */
struct omb_trace_event {
	uint64_t time_us;
	size_t channel;
	bool sent; /* else received */
	/* OMB_OK, or why received bytes were dropped. OMB_ERROR_TIMEOUT on a whole
	 * TCP frame, or on bytes that a serial line held before a request: they belong to no open
	 * request, such as a late reply.
	 *
	 * For the slave of a serial line: OMB_ERROR_UNIT_MISMATCH on frames that it does not
	 * answer, because they are for or from another unit, or because more bytes followed at
	 * once; with local_echo also on bytes that came before the reply to the last request
	 * began. OMB_ERROR_TIMEOUT on a request that is too old. OMB_ERROR_CHECKSUM
	 * also on bytes that do not begin at the start of a frame.
	 *
	 * OMB_OK on a received request means that the slave carries it out, not that it
	 * replies. A reply has its own event, with sent set, when the driver has all of it. If none
	 * follows before the next request, the request was a broadcast, or the reply was dropped
	 * because it came too late, or the port failed. */
	enum omb_result result;
	/* The whole frame, or the part that came; for a slave also several frames that it drops
	 * together. Valid only during the call. */
	const uint8_t *data;
	size_t length;
};

#ifdef __cplusplus
}
#endif

#endif /* OMB_TRANSPORT_H_ */
