/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The other end of a TCP connection for the tests: sockets on the loopback addresses only, with a
 * port that the system chooses. A failure of the test's own calls ends the program. The including
 * file defines _POSIX_C_SOURCE first.
 */
#ifndef LOOPBACK_H_
#define LOOPBACK_H_

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define LOOPBACK_LIMIT_MS 10000

static void loopback_require(bool condition, const char *what)
{
	if (!condition) {
		perror(what);
		exit(2);
	}
}

/* Listens on 127.0.0.1 or ::1. *port is 0 for a free one, and is then set. */
static inline int loopback_listen(int family, uint16_t *port, int backlog)
{
	struct sockaddr_storage address = {0};
	struct sockaddr_in *v4 = (struct sockaddr_in *)&address;
	struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)&address;
	socklen_t length = family == AF_INET ? sizeof(*v4) : sizeof(*v6);
	int listener = socket(family, SOCK_STREAM, 0);
	const int on = 1;

	loopback_require(listener >= 0, "socket");
	(void)setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	address.ss_family = (sa_family_t)family;
	if (family == AF_INET) {
		(void)inet_pton(AF_INET, "127.0.0.1", &v4->sin_addr);
		v4->sin_port = htons(*port);
	} else {
		v6->sin6_addr = in6addr_loopback;
		v6->sin6_port = htons(*port);
	}
	loopback_require(bind(listener, (struct sockaddr *)&address, length) == 0, "bind");
	loopback_require(listen(listener, backlog) == 0, "listen");
	loopback_require(getsockname(listener, (struct sockaddr *)&address, &length) == 0,
			 "getsockname");
	*port = ntohs(family == AF_INET ? v4->sin_port : v6->sin6_port);
	return listener;
}

/* Some systems and containers have no IPv6. */
static inline bool loopback_has_ipv6(void)
{
	struct sockaddr_in6 address = {.sin6_family = AF_INET6, .sin6_addr = in6addr_loopback};
	int probe = socket(AF_INET6, SOCK_STREAM, 0);
	bool found = probe >= 0 &&
		     bind(probe, (struct sockaddr *)&address, sizeof(address)) == 0;

	if (probe >= 0) {
		(void)close(probe);
	}
	return found;
}

static inline void loopback_wait_readable(int socket)
{
	struct pollfd entry = {.fd = socket, .events = POLLIN};

	loopback_require(poll(&entry, 1, LOOPBACK_LIMIT_MS) == 1, "nothing to receive");
}

static inline int loopback_accept(int listener)
{
	int peer;

	loopback_wait_readable(listener);
	peer = accept(listener, NULL, NULL);
	loopback_require(peer >= 0, "accept");
	return peer;
}

/* Receives exactly length bytes; false when the other end closed. */
static inline bool loopback_receive(int peer, uint8_t *data, size_t length)
{
	while (length > 0U) {
		ssize_t count;

		loopback_wait_readable(peer);
		count = recv(peer, data, length, 0);
		if (count <= 0) {
			return false;
		}
		data += count;
		length -= (size_t)count;
	}
	return true;
}

#endif /* LOOPBACK_H_ */
