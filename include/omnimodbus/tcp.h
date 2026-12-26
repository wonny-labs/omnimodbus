/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The TCP transport for the sockets of POSIX and of Zephyr, for a client or a server. Modbus has no
 * login and no encryption, so use it only on a protected network.
 *
 * On Zephyr, a call that otherwise never waits can wait for a short time. When Zephyr's own network
 * has no free buffer, it waits for one when a connection is opened or closed, sends or receives,
 * although the socket is non-blocking: each time for about CONFIG_NET_TCP_PKT_ALLOC_TIMEOUT, which is
 * 100 ms by default and 10 ms at the shortest. In one call of the library, the waits of all its
 * connections add up, and those of all addresses that a client tries.
 */
#ifndef OMNIMODBUS_TCP_H_
#define OMNIMODBUS_TCP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __ZEPHYR__
#include <zephyr/net/socket.h>
#else
#include <poll.h>
#endif

#include <omnimodbus/transport.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The port that is registered for Modbus (MTG 3.1.3). */
#define OMNIMODBUS_TCP_PORT 502U
/* The unit for a device that is connected directly by TCP (MTG 4.4.1.2). A gateway needs the unit
 * of the device behind it. */
#define OMNIMODBUS_UNIT_TCP 0xFFU

/* How many addresses of a host name are kept. */
#define OMNIMODBUS_TCP_ADDRESSES 4U

/* An entry of poll(), or of zsock_poll() on Zephyr. */
#ifdef __ZEPHYR__
typedef struct zsock_pollfd omnimodbus_pollfd;
#else
typedef struct pollfd omnimodbus_pollfd;
#endif

/* Memory for one socket of a server. The member is private. */
struct omnimodbus_tcp_slot {
	omnimodbus_pollfd entry;
};

/* The object must stay in place while a client or server uses it. The members except transport are
 * private. */
struct omnimodbus_tcp {
	struct omnimodbus_transport transport;
	struct omnimodbus_address addresses[OMNIMODBUS_TCP_ADDRESSES]; /* a server uses the first */
	uint8_t address_count;
	uint8_t current; /* the address in use, or the next one to try */
	uint8_t untried; /* addresses left in this attempt */
	bool connecting;
	/* One for each channel, and for a server one more behind them, which listens. In entry, fd is
	 * -1 when the socket is closed, and events are what wait() waits for. */
	struct omnimodbus_tcp_slot *slots;
	size_t slot_count;
	struct omnimodbus_tcp_slot client_slot;
	int accepted; /* a new client before assign() or reject(), else -1 */
};

/* Prepares a connection to a server and stores its address; omnimodbus_client_open() connects. host
 * is an IPv4 or IPv6 address, or a name. A name is looked up here, once, and this function waits
 * for the answer. If it has several addresses, a connection tries them in turn. On Zephyr, the
 * lookup ends after about 5 s and needs CONFIG_DNS_RESOLVER; without it, only addresses work.
 *
 * Returns OMNIMODBUS_OK, OMNIMODBUS_ERROR_ARGUMENT, OMNIMODBUS_ERROR_HOST when the name has no
 * address, or OMNIMODBUS_ERROR_SYSTEM; see tcp->transport.system_error. After an error,
 * omnimodbus_client_open() refuses the object. Nothing has to be freed: the only resource is the
 * socket, which omnimodbus_client_close() closes. Do not call this function for an object that a
 * client uses. */
enum omnimodbus_result omnimodbus_tcp_client(struct omnimodbus_tcp *tcp, const char *host,
					     uint16_t port);

/* Prepares a server and stores its address; omnimodbus_server_open() listens. address is the IPv4
 * or IPv6 address of one interface of this computer, not a name. The server then takes clients only
 * there: "127.0.0.1" and "::1" for clients on this computer only. "0.0.0.0" means all IPv4
 * addresses, and "::" all IPv6 addresses. An IPv6 server takes no IPv4 clients; open two servers
 * for both.
 *
 * With port 0, the system chooses a free port each time the server opens; omnimodbus_tcp_port()
 * tells it. On many systems, a port below 1024 needs a special right, and also OMNIMODBUS_TCP_PORT
 * is one.
 *
 * slots has one member for each client that can be connected, and one more for listening: at least
 * 2. It must stay in place as long as tcp. On Zephyr, CONFIG_ZVFS_POLL_MAX is the largest number;
 * with more, omnimodbus_server_open() returns OMNIMODBUS_ERROR_SYSTEM and system_error is ENOMEM.
 *
 * Returns OMNIMODBUS_OK, OMNIMODBUS_ERROR_ARGUMENT, or OMNIMODBUS_ERROR_SYSTEM. After an error,
 * omnimodbus_server_open() refuses the object. Nothing has to be freed: the only resources are
 * sockets, which omnimodbus_server_close() closes. Do not call this function for an object that a
 * server uses. */
enum omnimodbus_result omnimodbus_tcp_server(struct omnimodbus_tcp *tcp, const char *address,
					     uint16_t port, struct omnimodbus_tcp_slot *slots,
					     size_t slot_count);

/* The port on which a server listens now, or 0 if it does not listen. */
uint16_t omnimodbus_tcp_port(const struct omnimodbus_tcp *tcp);

/* For an own event loop: fills the entries of poll(), or of zsock_poll() on Zephyr, with what the
 * connections wait for now, and returns their number: up to 1 for a client, up to slot_count for a
 * server. If that is more than size, only size entries are filled. Call it again after each step. */
size_t omnimodbus_tcp_poll_entries(const struct omnimodbus_tcp *tcp, omnimodbus_pollfd *entries,
				   size_t size);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_TCP_H_ */
