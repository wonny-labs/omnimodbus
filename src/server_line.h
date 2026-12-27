/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: what server.c and server_line.c share. All state is in struct omb_server and its
 * connections.
 */
#ifndef SERVER_LINE_H_
#define SERVER_LINE_H_

#include "times.h"
#include <omnimodbus/server.h>

/* The channel and the index of the connection of a serial line. */
#define LINE 0U

#define SEND_MS 5000U

enum phase {
	FREE, /* no client, or the serial port is closed */
	RECEIVING,
	REPLYING,
	DRAINING, /* serial line: the driver has the whole reply and still sends it */
	ECHOING, /* serial line: the line returns the reply */
};

/* The deadline of something that is left to do: step at once. */
#define AT_ONCE 0U

static inline uint64_t now_us(const struct omb_server *server)
{
	return server->transport->ops->now_us(server->transport->context);
}

static inline void want(const struct omb_server *server, size_t channel, unsigned int events)
{
	server->transport->ops->want(server->transport->context, channel, events);
}

/* In server.c */

void omb_server_trace(const struct omb_server *server, size_t channel, bool sent,
		      enum omb_result result, const uint8_t *data, size_t length);

/* Carries out a request under the lock of the application. Returns the length of the reply PDU, for
 * which there are OMB_PDU_MAX bytes. */
size_t omb_server_carry_out(const struct omb_server_settings *settings,
			    const struct omb_access *access, const uint8_t *request,
			    size_t request_length, uint8_t *reply);

/* In server_line.c */

/* Whether the slave can have the unit of the settings. */
bool omb_server_line_accepts(const struct omb_server_settings *settings);

/* The port has opened. The slave can be inside a frame, so it waits for a pause. */
void omb_server_line_begin(const struct omb_server *server);

/* At most one request: after RECEIVING, the phases only go forward to the next RECEIVING. */
enum omb_result omb_server_line_step(const struct omb_server *server);

/* Closes the port, because of a fault or because the server ends. Returns the reason. */
enum omb_result omb_server_line_end(const struct omb_server *server, enum omb_result reason);

#endif /* SERVER_LINE_H_ */
