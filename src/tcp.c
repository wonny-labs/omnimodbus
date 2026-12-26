/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The TCP transport on POSIX sockets; the headers state the contract. No socket call waits, because
 * every socket is non-blocking.
 */
#define _POSIX_C_SOURCE 200809L

#include <omnimodbus/tcp.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define NO_SOCKET (-1)

static uint64_t tcp_now_us(void *context)
{
	struct timespec now = {0};

	(void)context;
	(void)clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint64_t)now.tv_sec * 1000000U + (uint64_t)now.tv_nsec / 1000U;
}

static enum omb_result system_error(struct omb_tcp *tcp, int error)
{
	tcp->transport.system_error = error;
	return OMB_ERROR_SYSTEM;
}

static void close_socket(struct omb_tcp *tcp)
{
	if (tcp->socket != NO_SOCKET) {
		(void)close(tcp->socket);
		tcp->socket = NO_SOCKET;
	}
}

static socklen_t to_system_address(const struct omb_address *address,
				   struct sockaddr_storage *storage)
{
	struct sockaddr_in *v4 = (struct sockaddr_in *)storage;
	struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)storage;

	memset(storage, 0, sizeof(*storage));
	if (address->family == 4U) {
		v4->sin_family = AF_INET;
		v4->sin_port = htons(address->port);
		memcpy(&v4->sin_addr, address->bytes, sizeof(v4->sin_addr));
		return sizeof(*v4);
	}
	v6->sin6_family = AF_INET6;
	v6->sin6_port = htons(address->port);
	v6->sin6_scope_id = address->scope;
	memcpy(&v6->sin6_addr, address->bytes, sizeof(v6->sin6_addr));
	return sizeof(*v6);
}

/* Returns 0 or an errno value. */
static int set_options(int descriptor)
{
	const int on = 1;
	int flags = fcntl(descriptor, F_GETFL);

	if (flags < 0 || fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) != 0 ||
	    fcntl(descriptor, F_SETFD, FD_CLOEXEC) != 0) {
		return errno;
	}
	/* The TCP guide recommends these two (MTG 4.3.2). Modbus also works without them. */
	(void)setsockopt(descriptor, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
	(void)setsockopt(descriptor, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
	return 0;
}

/* Begins to connect to the current address. Returns 0 when it is connected, EINPROGRESS, or another
 * errno value; then there is no socket. */
static int begin_connect(struct omb_tcp *tcp)
{
	struct sockaddr_storage storage;
	socklen_t length = to_system_address(&tcp->addresses[tcp->current], &storage);
	int error;

	tcp->socket = socket(storage.ss_family, SOCK_STREAM, 0);
	if (tcp->socket < 0) {
		tcp->socket = NO_SOCKET;
		return errno;
	}
	error = set_options(tcp->socket);
	if (error == 0 && connect(tcp->socket, (const struct sockaddr *)&storage, length) != 0) {
		/* After EINTR the connection goes on in the background, too (POSIX, connect). */
		error = errno == EINTR ? EINPROGRESS : errno;
	}
	if (error != 0 && error != EINPROGRESS) {
		close_socket(tcp);
	}
	return error;
}

/* The same for a connection that has begun. */
static int continue_connect(struct omb_tcp *tcp)
{
	struct pollfd entry = {.fd = tcp->socket, .events = POLLOUT};
	int error = 0;
	socklen_t length = sizeof(error);

	if (poll(&entry, 1, 0) <= 0) {
		return EINPROGRESS;
	}
	if (getsockopt(tcp->socket, SOL_SOCKET, SO_ERROR, &error, &length) != 0) {
		error = errno;
	}
	if (error != 0) {
		close_socket(tcp);
	}
	return error;
}

static void take_next_address(struct omb_tcp *tcp)
{
	tcp->current = (uint8_t)((tcp->current + 1U) % tcp->address_count);
}

static enum omb_result tcp_open(void *context)
{
	struct omb_tcp *tcp = context;
	int error;

	if (tcp->connecting) {
		error = continue_connect(tcp);
	} else {
		tcp->untried = tcp->address_count;
		error = begin_connect(tcp);
	}
	while (error != 0 && error != EINPROGRESS) {
		take_next_address(tcp);
		tcp->untried--;
		if (tcp->untried == 0U) {
			break;
		}
		error = begin_connect(tcp);
	}
	tcp->connecting = error == EINPROGRESS;
	if (tcp->connecting) {
		return OMB_PENDING;
	}
	return error == 0 ? OMB_OK : system_error(tcp, error);
}

/* The result of a failed receive or send. */
static enum omb_result transfer_error(struct omb_tcp *tcp, int error)
{
	switch (error) {
	case EAGAIN:
#if EWOULDBLOCK != EAGAIN
	case EWOULDBLOCK:
#endif
	case EINTR:
		return OMB_OK; /* nothing now */
	case ECONNRESET:
	case EPIPE:
		return OMB_ERROR_CLOSED;
	default:
		return system_error(tcp, error);
	}
}

static enum omb_result tcp_receive(void *context, size_t channel, uint8_t *data, size_t size,
				   struct omb_received *received)
{
	struct omb_tcp *tcp = context;
	ssize_t count = recv(tcp->socket, data, size, 0);

	(void)channel;
	*received = (struct omb_received){.last_byte_us = tcp_now_us(context)};
	if (count < 0) {
		return transfer_error(tcp, errno);
	}
	if (count == 0) {
		return OMB_ERROR_CLOSED;
	}
	received->count = (size_t)count;
	return OMB_OK;
}

static enum omb_result tcp_send(void *context, size_t channel, const uint8_t *data, size_t length,
				size_t *count)
{
	struct omb_tcp *tcp = context;
	/* Without the flag, a closed connection ends the program with a signal. */
	ssize_t sent = send(tcp->socket, data, length, MSG_NOSIGNAL);

	(void)channel;
	*count = 0U;
	if (sent < 0) {
		return transfer_error(tcp, errno);
	}
	*count = (size_t)sent;
	return OMB_OK;
}

static bool tcp_sent(void *context, size_t channel)
{
	(void)context;
	(void)channel;
	return true;
}

static void tcp_want(void *context, size_t channel, unsigned int events)
{
	struct omb_tcp *tcp = context;

	(void)channel;
	tcp->events = (short)(((events & OMB_WANT_RECEIVE) != 0U ? POLLIN : 0) |
			      ((events & OMB_WANT_SEND) != 0U ? POLLOUT : 0));
}

size_t omb_tcp_poll_entries(const struct omb_tcp *tcp, omb_pollfd *entries, size_t size)
{
	short events = tcp->connecting && tcp->events != 0 ? POLLOUT : tcp->events;

	/* poll() reports a closed connection also without an event, so then there is no entry. */
	if (tcp->socket == NO_SOCKET || events == 0) {
		return 0U;
	}
	if (size > 0U) {
		entries[0] = (omb_pollfd){.fd = tcp->socket, .events = events};
	}
	return 1U;
}

static void tcp_wait(void *context, uint64_t until_us)
{
	struct omb_tcp *tcp = context;
	uint64_t now_us = tcp_now_us(context);
	uint64_t left_ms = 0U;
	omb_pollfd entry;
	nfds_t count = (nfds_t)omb_tcp_poll_entries(tcp, &entry, 1U);

	if (until_us > now_us) {
		/* Rounded up; otherwise the last part of a millisecond would be a busy loop. */
		left_ms = (until_us - now_us - 1U) / 1000U + 1U;
	}
	/* A signal or a time beyond the range of poll() ends the wait early, which is allowed. */
	(void)poll(&entry, count,
		   until_us == OMB_NEVER ? -1 : (int)(left_ms < INT_MAX ? left_ms : INT_MAX));
}

static void tcp_close(void *context, size_t channel)
{
	struct omb_tcp *tcp = context;

	(void)channel;
	if (tcp->connecting) {
		/* This address did not answer in time, so the next attempt begins with another. */
		take_next_address(tcp);
	}
	tcp->connecting = false;
	tcp->events = 0;
	close_socket(tcp);
}

static const struct omb_transport_ops client_ops = {
	.now_us = tcp_now_us,
	.open = tcp_open,
	.receive = tcp_receive,
	.send = tcp_send,
	.sent = tcp_sent,
	.want = tcp_want,
	.wait = tcp_wait,
	.close = tcp_close,
};

/* Stores an address of the system. Any other family is left out. */
static void add_address(struct omb_tcp *tcp, const struct sockaddr *from, uint16_t port)
{
	struct omb_address *to = &tcp->addresses[tcp->address_count];

	if (from->sa_family == AF_INET) {
		struct sockaddr_in v4;

		memcpy(&v4, from, sizeof(v4));
		memcpy(to->bytes, &v4.sin_addr, sizeof(v4.sin_addr));
		to->family = 4U;
	} else if (from->sa_family == AF_INET6) {
		struct sockaddr_in6 v6;

		memcpy(&v6, from, sizeof(v6));
		memcpy(to->bytes, &v6.sin6_addr, sizeof(v6.sin6_addr));
		to->scope = v6.sin6_scope_id;
		to->family = 6U;
	} else {
		return;
	}
	to->port = port;
	tcp->address_count++;
}

/* Also takes an IPv6 address with its interface, such as fe80::1%eth0. */
static enum omb_result look_up(struct omb_tcp *tcp, const char *host, uint16_t port)
{
	const struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
	struct addrinfo *list = NULL;
	int error = getaddrinfo(host, NULL, &hints, &list);

	if (error == EAI_SYSTEM) {
		return system_error(tcp, errno);
	}
	if (error == EAI_MEMORY) {
		return system_error(tcp, ENOMEM);
	}
	if (error != 0) {
		return OMB_ERROR_HOST;
	}
	for (const struct addrinfo *item = list;
	     item != NULL && tcp->address_count < OMB_TCP_ADDRESSES; item = item->ai_next) {
		add_address(tcp, item->ai_addr, port);
	}
	freeaddrinfo(list);
	return tcp->address_count > 0U ? OMB_OK : OMB_ERROR_HOST;
}

static enum omb_result find_addresses(struct omb_tcp *tcp, const char *host, uint16_t port)
{
	struct omb_address *address = &tcp->addresses[0];

	if (inet_pton(AF_INET, host, address->bytes) == 1) {
		address->family = 4U;
	} else if (inet_pton(AF_INET6, host, address->bytes) == 1) {
		address->family = 6U;
	} else {
		return look_up(tcp, host, port);
	}
	address->port = port;
	tcp->address_count = 1U;
	return OMB_OK;
}

enum omb_result omb_tcp_client(struct omb_tcp *tcp, const char *host, uint16_t port)
{
	enum omb_result result;

	if (tcp == NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	/* Without the functions, omb_client_open() refuses it. */
	*tcp = (struct omb_tcp){
		.transport = {.context = tcp, .framing = OMB_FRAMING_TCP},
		.socket = NO_SOCKET,
	};
	if (host == NULL || host[0] == '\0' || port == 0U) {
		return OMB_ERROR_ARGUMENT;
	}
	result = find_addresses(tcp, host, port);
	if (result == OMB_OK) {
		tcp->transport.ops = &client_ops;
	}
	return result;
}
