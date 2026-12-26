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

static void close_socket(int *descriptor)
{
	if (*descriptor != NO_SOCKET) {
		(void)close(*descriptor);
		*descriptor = NO_SOCKET;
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
	int *descriptor = &tcp->client_slot.entry.fd;
	int error;

	*descriptor = socket(storage.ss_family, SOCK_STREAM, 0);
	if (*descriptor < 0) {
		*descriptor = NO_SOCKET;
		return errno;
	}
	error = set_options(*descriptor);
	if (error == 0 && connect(*descriptor, (const struct sockaddr *)&storage, length) != 0) {
		/* After EINTR the connection goes on in the background, too (POSIX, connect). */
		error = errno == EINTR ? EINPROGRESS : errno;
	}
	if (error != 0 && error != EINPROGRESS) {
		close_socket(descriptor);
	}
	return error;
}

/* The same for a connection that has begun. */
static int continue_connect(struct omb_tcp *tcp)
{
	struct pollfd entry = {.fd = tcp->client_slot.entry.fd, .events = POLLOUT};
	int error = 0;
	socklen_t length = sizeof(error);

	if (poll(&entry, 1, 0) <= 0) {
		return EINPROGRESS;
	}
	if (getsockopt(entry.fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0) {
		error = errno;
	}
	if (error != 0) {
		close_socket(&tcp->client_slot.entry.fd);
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
	ssize_t count = recv(tcp->slots[channel].entry.fd, data, size, 0);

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
	ssize_t sent = send(tcp->slots[channel].entry.fd, data, length, MSG_NOSIGNAL);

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

/* The slot of a channel, also of OMB_LISTENER. */
static struct omb_tcp_slot *slot_of(struct omb_tcp *tcp, size_t channel)
{
	return &tcp->slots[channel == OMB_LISTENER ? tcp->slot_count - 1U : channel];
}

static void tcp_want(void *context, size_t channel, unsigned int events)
{
	slot_of(context, channel)->entry.events =
		(short)(((events & OMB_WANT_RECEIVE) != 0U ? POLLIN : 0) |
			((events & OMB_WANT_SEND) != 0U ? POLLOUT : 0));
}

size_t omb_tcp_poll_entries(const struct omb_tcp *tcp, omb_pollfd *entries, size_t size)
{
	size_t count = 0U;

	for (size_t i = 0U; i < tcp->slot_count; i++) {
		const omb_pollfd *from = &tcp->slots[i].entry;
		omb_pollfd entry = {.fd = from->fd, .events = from->events};

		/* poll() reports a closed connection also without an event, so then there is no
		 * entry. */
		if (entry.fd == NO_SOCKET || entry.events == 0) {
			continue;
		}
		if (tcp->connecting) {
			entry.events = POLLOUT;
		}
		if (count < size) {
			entries[count] = entry;
		}
		count++;
	}
	return count;
}

/* The time until until_us for poll(). */
static int poll_timeout(uint64_t until_us)
{
	uint64_t now_us = tcp_now_us(NULL);
	uint64_t left_ms = 0U;

	if (until_us == OMB_NEVER) {
		return -1;
	}
	if (until_us > now_us) {
		/* Rounded up; otherwise the last part of a millisecond would be a busy loop. */
		left_ms = (until_us - now_us - 1U) / 1000U + 1U;
	}
	return (int)(left_ms < INT_MAX ? left_ms : INT_MAX);
}

/* In both waits, a signal or a time beyond the range of poll() ends the wait early, which is
 * allowed. */
static void client_wait(void *context, uint64_t until_us)
{
	omb_pollfd entry;
	nfds_t count = (nfds_t)omb_tcp_poll_entries(context, &entry, 1U);

	(void)poll(&entry, count, poll_timeout(until_us));
}

static void tcp_close(void *context, size_t channel)
{
	struct omb_tcp *tcp = context;
	struct omb_tcp_slot *slot = slot_of(tcp, channel);

	if (tcp->connecting) {
		/* This address did not answer in time, so the next attempt begins with another. */
		take_next_address(tcp);
	}
	tcp->connecting = false;
	slot->entry.events = 0;
	close_socket(&slot->entry.fd);
}

static const struct omb_transport_ops client_ops = {
	.now_us = tcp_now_us,
	.open = tcp_open,
	.receive = tcp_receive,
	.send = tcp_send,
	.sent = tcp_sent,
	.want = tcp_want,
	.wait = client_wait,
	.close = tcp_close,
};

/* The server */

/* poll() takes the slots of a server as its entries. */
typedef char slot_is_one_entry[sizeof(struct omb_tcp_slot) == sizeof(omb_pollfd) ? 1 : -1];

static int poll_slots(struct omb_tcp *tcp, int timeout)
{
	/* Not &tcp->slots[0].entry: a C library that checks sizes takes that for one entry. */
	return poll((omb_pollfd *)(void *)tcp->slots, (nfds_t)tcp->slot_count, timeout);
}

/* Listens on the address of the server. Returns 0 or an errno value; then there is no socket. */
static int begin_listen(struct omb_tcp *tcp)
{
	struct sockaddr_storage storage;
	socklen_t length = to_system_address(&tcp->addresses[0], &storage);
	int *descriptor = &slot_of(tcp, OMB_LISTENER)->entry.fd;
	const int on = 1;
	int error;

	*descriptor = socket(storage.ss_family, SOCK_STREAM, 0);
	if (*descriptor < 0) {
		*descriptor = NO_SOCKET;
		return errno;
	}
	error = set_options(*descriptor);
	/* Without it, the server cannot start again while the system still keeps a connection that
	 * it closed (MTG 4.3.2). */
	(void)setsockopt(*descriptor, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	/* Otherwise IPv4 clients have an IPv6 form of their address, which a filter may miss. */
	if (error == 0 && storage.ss_family == AF_INET6 &&
	    setsockopt(*descriptor, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on)) != 0) {
		error = errno;
	}
	if (error == 0 && (bind(*descriptor, (const struct sockaddr *)&storage, length) != 0 ||
			   listen(*descriptor, SOMAXCONN) != 0)) {
		error = errno;
	}
	/* The system may limit the entries of poll(). Then every wait would end at once. */
	if (error == 0 && poll_slots(tcp, 0) < 0 && errno != EINTR) {
		error = errno;
	}
	if (error != 0) {
		close_socket(descriptor);
	}
	return error;
}

static enum omb_result server_open(void *context)
{
	int error;

	if (slot_of(context, OMB_LISTENER)->entry.fd != NO_SOCKET) {
		return OMB_ERROR_ARGUMENT;
	}
	error = begin_listen(context);
	return error == 0 ? OMB_OK : system_error(context, error);
}

/* Stores an address of the system; false for any other family. */
static bool from_system_address(const struct sockaddr *from, struct omb_address *to)
{
	*to = (struct omb_address){0};
	if (from->sa_family == AF_INET) {
		struct sockaddr_in v4;

		memcpy(&v4, from, sizeof(v4));
		memcpy(to->bytes, &v4.sin_addr, sizeof(v4.sin_addr));
		to->port = ntohs(v4.sin_port);
		to->family = 4U;
		return true;
	}
	if (from->sa_family == AF_INET6) {
		struct sockaddr_in6 v6;

		memcpy(&v6, from, sizeof(v6));
		memcpy(to->bytes, &v6.sin6_addr, sizeof(v6.sin6_addr));
		to->port = ntohs(v6.sin6_port);
		to->scope = v6.sin6_scope_id;
		to->family = 6U;
		return true;
	}
	return false;
}

static enum omb_result accept_error(struct omb_tcp *tcp, int error)
{
	switch (error) {
	case EAGAIN:
#if EWOULDBLOCK != EAGAIN
	case EWOULDBLOCK:
#endif
	case EINTR:
	case ECONNABORTED: /* the client gave up in the meantime */
		return OMB_PENDING;
	case EBADF:
	case EINVAL:
	case ENOTSOCK:
		return system_error(tcp, error); /* this socket does not listen any more */
	default:
		/* No descriptor or memory, or a fault of the network, which Linux reports here. The
		 * pause also keeps an unknown lasting error from being asked for without end. */
		return OMB_ERROR_BUSY;
	}
}

static enum omb_result server_accept(void *context, struct omb_address *peer)
{
	struct omb_tcp *tcp = context;
	struct sockaddr_storage storage = {0};
	socklen_t length = sizeof(storage);
	int descriptor = accept(slot_of(tcp, OMB_LISTENER)->entry.fd, (struct sockaddr *)&storage,
				&length);

	if (descriptor < 0) {
		return accept_error(tcp, errno);
	}
	/* Some systems give no address for a client that has already gone. */
	if (set_options(descriptor) != 0 ||
	    !from_system_address((const struct sockaddr *)&storage, peer)) {
		(void)close(descriptor);
		return OMB_PENDING;
	}
	tcp->accepted = descriptor;
	return OMB_OK;
}

static void server_assign(void *context, size_t channel)
{
	struct omb_tcp *tcp = context;

	tcp->slots[channel].entry = (omb_pollfd){.fd = tcp->accepted};
	tcp->accepted = NO_SOCKET;
}

static void server_reject(void *context)
{
	close_socket(&((struct omb_tcp *)context)->accepted);
}

/* poll() ignores a negative descriptor (POSIX, poll). This function makes one of the descriptor of
 * each slot without a wanted event, and in a second call the descriptor again. NO_SOCKET stays. */
static void hide_or_show_unwanted(struct omb_tcp *tcp)
{
	for (size_t i = 0U; i < tcp->slot_count; i++) {
		omb_pollfd *entry = &tcp->slots[i].entry;

		if (entry->events == 0) {
			entry->fd = 2 * NO_SOCKET - entry->fd;
		}
	}
}

static void server_wait(void *context, uint64_t until_us)
{
	hide_or_show_unwanted(context);
	(void)poll_slots(context, poll_timeout(until_us));
	hide_or_show_unwanted(context);
}

static const struct omb_transport_ops server_ops = {
	.now_us = tcp_now_us,
	.open = server_open,
	.accept = server_accept,
	.assign = server_assign,
	.reject = server_reject,
	.receive = tcp_receive,
	.send = tcp_send,
	.sent = tcp_sent,
	.want = tcp_want,
	.wait = server_wait,
	.close = tcp_close,
};

uint16_t omb_tcp_port(const struct omb_tcp *tcp)
{
	struct sockaddr_storage storage = {0};
	socklen_t length = sizeof(storage);
	struct omb_address address;

	if (tcp->transport.ops != &server_ops ||
	    getsockname(tcp->slots[tcp->slot_count - 1U].entry.fd, (struct sockaddr *)&storage,
			&length) != 0 ||
	    !from_system_address((const struct sockaddr *)&storage, &address)) {
		return 0U;
	}
	return address.port;
}

/* Preparation: the addresses */

/* Also takes an IPv6 address with its interface, such as fe80::1%eth0. */
static enum omb_result look_up(struct omb_tcp *tcp, const char *host, uint16_t port, int family,
			       int flags)
{
	const struct addrinfo hints = {
		.ai_family = family, .ai_socktype = SOCK_STREAM, .ai_flags = flags};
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
		struct omb_address *address = &tcp->addresses[tcp->address_count];

		if (from_system_address(item->ai_addr, address)) {
			address->port = port;
			tcp->address_count++;
		}
	}
	freeaddrinfo(list);
	return tcp->address_count > 0U ? OMB_OK : OMB_ERROR_HOST;
}

/* Reads an address in numbers; false when it is none, or names its interface. */
static bool get_numeric(struct omb_tcp *tcp, const char *text, uint16_t port)
{
	struct omb_address *address = &tcp->addresses[0];

	/* POSIX does not define an interface for inet_pton(), and some systems hide it in the
	 * address. */
	if (strchr(text, '%') != NULL) {
		return false;
	}
	if (inet_pton(AF_INET, text, address->bytes) == 1) {
		address->family = 4U;
	} else if (inet_pton(AF_INET6, text, address->bytes) == 1) {
		address->family = 6U;
	} else {
		return false;
	}
	address->port = port;
	tcp->address_count = 1U;
	return true;
}

/* An object without a socket. Without the functions of a transport, omb_client_open() and
 * omb_server_open() refuse it. */
static void prepare(struct omb_tcp *tcp)
{
	*tcp = (struct omb_tcp){
		.transport = {.context = tcp, .framing = OMB_FRAMING_TCP},
		.client_slot = {{.fd = NO_SOCKET}},
		.accepted = NO_SOCKET,
	};
}

enum omb_result omb_tcp_client(struct omb_tcp *tcp, const char *host, uint16_t port)
{
	enum omb_result result = OMB_OK;

	if (tcp == NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	prepare(tcp);
	if (host == NULL || host[0] == '\0' || port == 0U) {
		return OMB_ERROR_ARGUMENT;
	}
	if (!get_numeric(tcp, host, port)) {
		result = look_up(tcp, host, port, AF_UNSPEC, 0);
	}
	if (result == OMB_OK) {
		tcp->transport.ops = &client_ops;
		tcp->transport.channel_count = 1U;
		tcp->slots = &tcp->client_slot;
		tcp->slot_count = 1U;
	}
	return result;
}

enum omb_result omb_tcp_server(struct omb_tcp *tcp, const char *address, uint16_t port,
			       struct omb_tcp_slot *slots, size_t slot_count)
{
	enum omb_result result = OMB_OK;

	if (tcp == NULL) {
		return OMB_ERROR_ARGUMENT;
	}
	prepare(tcp);
	if (address == NULL || slots == NULL || slot_count < 2U) {
		return OMB_ERROR_ARGUMENT;
	}
	if (!get_numeric(tcp, address, port)) {
		/* Not without an interface: the system also takes "0" for all addresses. */
		if (strchr(address, '%') == NULL) {
			return OMB_ERROR_ARGUMENT;
		}
		result = look_up(tcp, address, port, AF_INET6, AI_NUMERICHOST);
		/* Not every system refuses an interface that does not exist. */
		if (result == OMB_ERROR_HOST ||
		    (result == OMB_OK && tcp->addresses[0].scope == 0U)) {
			return OMB_ERROR_ARGUMENT;
		}
	}
	if (result != OMB_OK) {
		return result;
	}
	for (size_t i = 0U; i < slot_count; i++) {
		slots[i].entry = (omb_pollfd){.fd = NO_SOCKET};
	}
	tcp->transport.ops = &server_ops;
	tcp->transport.channel_count = slot_count - 1U;
	tcp->slots = slots;
	tcp->slot_count = slot_count;
	return OMB_OK;
}
