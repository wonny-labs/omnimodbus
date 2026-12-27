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
 *
 * Cited below: MTG is "MODBUS Messaging on TCP/IP Implementation Guide V1.0b".
 */
#ifndef OMB_TCP_H_
#define OMB_TCP_H_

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
#define OMB_TCP_PORT 502U
/* The unit for a device that is connected directly by TCP (MTG 4.4.1.2). A gateway needs the unit
 * of the device behind it. */
#define OMB_UNIT_TCP 0xFFU

/* How many addresses of a host name are kept. */
#define OMB_TCP_ADDRESSES 4U

/* An entry of poll(), or of zsock_poll() on Zephyr. */
#ifdef __ZEPHYR__
typedef struct zsock_pollfd omb_pollfd;
#else
typedef struct pollfd omb_pollfd;
#endif

/* Prepare it where it is used, and do not copy or move it after that: it has pointers to itself.
 * The members except transport are private. */
struct omb_tcp {
	struct omb_transport transport;
	struct omb_peer_address addresses[OMB_TCP_ADDRESSES]; /* a server uses the first */
	uint8_t address_count;
	uint8_t current; /* the address in use, or the next one to try */
	uint8_t untried; /* addresses left in this attempt */
	bool connecting;
	/* One for each channel, and for a server one more behind them, which listens. fd is -1 when
	 * the socket is closed, and events are what wait() waits for. */
	omb_pollfd *entries;
	size_t entry_count;
	omb_pollfd client_entry;
	int accepted; /* a new client before assign() or reject(), else -1 */
};

/**
 * @brief Prepares a connection to a server and stores its address; omb_client_open() connects.
 *
 * A name is looked up here, once, and this function waits for the answer. If it has several
 * addresses, a connection tries them in turn, see omb_client_settings.connect_ms. On Zephyr, the
 * lookup ends after about 5 s and needs CONFIG_DNS_RESOLVER; without it, only addresses work.
 *
 * After an error, omb_client_open() refuses the object. Nothing has to be freed: the only resource is
 * the socket, which omb_client_close() closes. Do not call this function for an object that a client
 * uses.
 *
 * @param tcp   The object to prepare.
 * @param host  An IPv4 or IPv6 address, or a name.
 * @param port  The port of the server, not 0, for example OMB_TCP_PORT.
 * @return OMB_OK, OMB_ERROR_ARGUMENT, OMB_ERROR_HOST when the name has no address, or
 * OMB_ERROR_SYSTEM; see tcp->transport.system_error.
 */
enum omb_result omb_tcp_client_init(struct omb_tcp *tcp, const char *host,
				    uint16_t port);

/**
 * @brief Prepares a server and stores its address; omb_server_open() listens.
 *
 * On many systems, a port below 1024 needs a special right, and also OMB_TCP_PORT is one. On Zephyr,
 * CONFIG_ZVFS_POLL_MAX is the largest number of entries; with more, omb_server_open() returns
 * OMB_ERROR_SYSTEM and system_error is ENOMEM.
 *
 * After an error, omb_server_open() refuses the object. Nothing has to be freed: the only resources
 * are sockets, which omb_server_close() closes. Do not call this function for an object that a server
 * uses.
 *
 * @param tcp          The object to prepare.
 * @param address      The IPv4 or IPv6 address of one interface of this computer, not a name. The
 *                     server then takes clients only there: "127.0.0.1" and "::1" for clients on
 *                     this computer only. "0.0.0.0" means all IPv4 addresses, and "::" all IPv6
 *                     addresses. An IPv6 server takes no IPv4 clients; open two servers for both.
 * @param port         The port; with 0, the system chooses a free port each time the server opens,
 *                     and omb_tcp_port() tells it.
 * @param entries      Memory for the sockets: one entry for each client that can be connected, and
 *                     one more for listening. It must stay in place as long as tcp, and only the
 *                     library uses it; for an own poll(), see omb_tcp_poll_entries().
 * @param entry_count  The number of entries, at least 2.
 * @return OMB_OK, OMB_ERROR_ARGUMENT, or OMB_ERROR_SYSTEM.
 */
enum omb_result omb_tcp_server_init(struct omb_tcp *tcp, const char *address,
				    uint16_t port, omb_pollfd *entries,
				    size_t entry_count);

/**
 * @brief The port on which a server listens now.
 *
 * @param tcp  A prepared object.
 * @return The port, or 0 if it does not listen.
 */
uint16_t omb_tcp_port(const struct omb_tcp *tcp);

/**
 * @brief For an own event loop: fills the entries of poll(), or of zsock_poll() on Zephyr, with what
 * the connections wait for now.
 *
 * Call it again after each step.
 *
 * @param tcp      A prepared object.
 * @param entries  Gets the entries.
 * @param size     The number of entries that fit.
 * @return The number of entries: up to 1 for a client, up to entry_count for a server. If that is
 * more than size, only size entries are filled.
 */
size_t omb_tcp_poll_entries(const struct omb_tcp *tcp, omb_pollfd *entries,
			    size_t size);

#ifdef __cplusplus
}
#endif

#endif /* OMB_TCP_H_ */
