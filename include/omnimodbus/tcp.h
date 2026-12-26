/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The TCP transport for POSIX sockets, for a client. Modbus has no login and no encryption, so use
 * it only on a protected network.
 */
#ifndef OMNIMODBUS_TCP_H_
#define OMNIMODBUS_TCP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <poll.h>

#include <omnimodbus/transport.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The port that is registered for Modbus (MTG 3.1.3). */
#define OMB_TCP_PORT 502U
/* The unit for a device that is connected directly by TCP (MTG 4.4.1.2). A gateway needs the unit
 * of the device behind it. */
#define OMB_UNIT_TCP 0xFFU

/* How many addresses of a host name are kept. */
#define OMB_TCP_ADDRESSES 4U

typedef struct pollfd omb_pollfd;

/* The object must stay in place while a client uses it. The members except transport are
 * private. */
struct omb_tcp {
	struct omb_transport transport;
	struct omb_address addresses[OMB_TCP_ADDRESSES];
	uint8_t address_count;
	uint8_t current; /* the address in use, or the next one to try */
	uint8_t untried; /* addresses left in this attempt */
	bool connecting;
	int socket; /* -1: closed */
	short events;
};

/* Prepares a connection to a server and stores its address; omb_client_open() connects. host is an
 * IPv4 or IPv6 address, or a name. A name is looked up here, once, and this lookup is the only thing
 * that can wait. If it has several addresses, a connection tries them in turn.
 *
 * Returns OMB_OK, OMB_ERROR_ARGUMENT, OMB_ERROR_HOST when the name has no address, or
 * OMB_ERROR_SYSTEM; see tcp->transport.system_error. After an error, omb_client_open() refuses the
 * object. Nothing has to be freed: the only resource is
 * the socket, which omb_client_close() closes. Do not call this function for an object that a client
 * uses. */
enum omb_result omb_tcp_client(struct omb_tcp *tcp, const char *host, uint16_t port);

/* For an own event loop: fills the entries of poll() with what the connection waits for now, and
 * returns their number, 0 or 1. If that is more than size, only size entries are filled. Call it
 * again after each step. */
size_t omb_tcp_poll_entries(const struct omb_tcp *tcp, omb_pollfd *entries, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_TCP_H_ */
