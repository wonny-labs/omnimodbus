/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The TCP transport on the sockets of POSIX and of Zephyr; the headers state the contract. No socket
 * call waits, because every socket is non-blocking; tcp.h names the exception on Zephyr.
 */
#define _POSIX_C_SOURCE 200809L

#include "sockets.h"
#include "system_clock.h"
#include <omnimodbus/tcp.h>

#include <string.h>

#define NO_SOCKET (-1)

static enum omnimodbus_result system_error(struct omnimodbus_tcp *tcp, int error)
{
	tcp->transport.system_error = error;
	return OMNIMODBUS_ERROR_SYSTEM;
}

static void close_socket(int *descriptor)
{
	if (*descriptor != NO_SOCKET) {
		(void)os_close(*descriptor);
		*descriptor = NO_SOCKET;
	}
}

static os_socklen_t to_system_address(const struct omnimodbus_address *address,
				      union os_address *to)
{
	memset(to, 0, sizeof(*to));
	if (address->family == 4U) {
		to->v4.sin_family = OS_AF_INET;
		to->v4.sin_port = os_htons(address->port);
		memcpy(&to->v4.sin_addr, address->bytes, sizeof(to->v4.sin_addr));
		return sizeof(to->v4);
	}
	to->v6.sin6_family = OS_AF_INET6;
	to->v6.sin6_port = os_htons(address->port);
	to->v6.sin6_scope_id = (os_scope_t)address->scope;
	memcpy(&to->v6.sin6_addr, address->bytes, sizeof(to->v6.sin6_addr));
	return sizeof(to->v6);
}

/* Returns 0 or an errno value. */
static int set_options(int descriptor)
{
	const int on = 1;
	int error = os_set_nonblocking(descriptor);

	if (error != 0) {
		return error;
	}
	/* The TCP guide recommends these two (MTG 4.3.2). Modbus also works without them. */
	(void)os_setsockopt(descriptor, OS_IPPROTO_TCP, OS_TCP_NODELAY, &on, sizeof(on));
	(void)os_setsockopt(descriptor, OS_SOL_SOCKET, OS_SO_KEEPALIVE, &on, sizeof(on));
	return 0;
}

/* Begins to connect to the current address. Returns 0 when it is connected, EINPROGRESS, or another
 * errno value; then there is no socket. */
static int begin_connect(struct omnimodbus_tcp *tcp)
{
	union os_address address;
	os_socklen_t length = to_system_address(&tcp->addresses[tcp->current], &address);
	int *descriptor = &tcp->client_slot.entry.fd;
	int error;

	*descriptor = os_socket(address.any.sa_family, OS_SOCK_STREAM, OS_IPPROTO_TCP);
	if (*descriptor < 0) {
		*descriptor = NO_SOCKET;
		return errno;
	}
	error = set_options(*descriptor);
	if (error == 0 && os_connect(*descriptor, &address.any, length) != 0) {
		/* After EINTR the connection goes on in the background, too (POSIX, connect). */
		error = errno == EINTR ? EINPROGRESS : errno;
	}
	if (error != 0 && error != EINPROGRESS) {
		close_socket(descriptor);
	}
	return error;
}

/* The same for a connection that has begun. */
static int continue_connect(struct omnimodbus_tcp *tcp)
{
	omnimodbus_pollfd entry = {.fd = tcp->client_slot.entry.fd, .events = OS_POLLOUT};
	int error = 0;
	os_socklen_t length = sizeof(error);

	if (os_poll(&entry, 1, 0) <= 0) {
		return EINPROGRESS;
	}
	if (os_getsockopt(entry.fd, OS_SOL_SOCKET, OS_SO_ERROR, &error, &length) != 0) {
		error = errno;
	}
	if (error != 0) {
		close_socket(&tcp->client_slot.entry.fd);
	}
	return error;
}

static void take_next_address(struct omnimodbus_tcp *tcp)
{
	tcp->current = (uint8_t)((tcp->current + 1U) % tcp->address_count);
}

static enum omnimodbus_result tcp_open(void *context)
{
	struct omnimodbus_tcp *tcp = context;
	int error;

	if (tcp->connecting) {
		error = continue_connect(tcp);
	} else if (tcp->client_slot.entry.fd != NO_SOCKET) {
		return OMNIMODBUS_ERROR_ARGUMENT;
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
		return OMNIMODBUS_PENDING;
	}
	return error == 0 ? OMNIMODBUS_OK : system_error(tcp, error);
}

/* The result of a failed receive or send. */
static enum omnimodbus_result transfer_error(struct omnimodbus_tcp *tcp, int error)
{
	switch (error) {
	case EAGAIN:
#if EWOULDBLOCK != EAGAIN
	case EWOULDBLOCK:
#endif
	case EINTR:
		return OMNIMODBUS_OK; /* nothing now */
	case ECONNRESET:
	case ENOTCONN: /* Zephyr, for a connection that has ended */
	case EPIPE:
		return OMNIMODBUS_ERROR_CLOSED;
	default:
		return system_error(tcp, error);
	}
}

static enum omnimodbus_result tcp_receive(void *context, size_t channel, uint8_t *data, size_t size,
					  struct omnimodbus_received *received)
{
	struct omnimodbus_tcp *tcp = context;
	ssize_t count = os_recv(tcp->slots[channel].entry.fd, data, size, 0);

	*received = (struct omnimodbus_received){.last_byte_us = system_now_us(context)};
	if (count < 0) {
		return transfer_error(tcp, errno);
	}
	if (count == 0) {
		return OMNIMODBUS_ERROR_CLOSED;
	}
	received->count = (size_t)count;
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result tcp_send(void *context, size_t channel, const uint8_t *data,
				       size_t length, size_t *count)
{
	struct omnimodbus_tcp *tcp = context;
	/* Without the flag, a closed connection ends the program with a signal. */
	ssize_t sent = os_send(tcp->slots[channel].entry.fd, data, length, OS_MSG_NOSIGNAL);

	*count = 0U;
	if (sent < 0) {
		/* Zephyr: others have all network buffers at this moment. */
		return errno == ENOBUFS ? OMNIMODBUS_OK : transfer_error(tcp, errno);
	}
	*count = (size_t)sent;
	return OMNIMODBUS_OK;
}

static bool tcp_sent(void *context, size_t channel)
{
	(void)context;
	(void)channel;
	return true;
}

/* The slot of a channel, also of OMNIMODBUS_LISTENER. */
static struct omnimodbus_tcp_slot *slot_of(struct omnimodbus_tcp *tcp, size_t channel)
{
	return &tcp->slots[channel == OMNIMODBUS_LISTENER ? tcp->slot_count - 1U : channel];
}

static void tcp_want(void *context, size_t channel, unsigned int events)
{
	slot_of(context, channel)->entry.events =
		(short)(((events & OMNIMODBUS_WANT_RECEIVE) != 0U ? OS_POLLIN : 0) |
			((events & OMNIMODBUS_WANT_SEND) != 0U ? OS_POLLOUT : 0));
}

size_t omnimodbus_tcp_poll_entries(const struct omnimodbus_tcp *tcp, omnimodbus_pollfd *entries,
				   size_t size)
{
	size_t count = 0U;

	for (size_t i = 0U; i < tcp->slot_count; i++) {
		const omnimodbus_pollfd *from = &tcp->slots[i].entry;
		omnimodbus_pollfd entry = {.fd = from->fd, .events = from->events};

		/* poll() reports a closed connection also without an event, so then there is no
		 * entry. */
		if (entry.fd == NO_SOCKET || entry.events == 0) {
			continue;
		}
		if (tcp->connecting) {
			entry.events = OS_POLLOUT;
		}
		if (count < size) {
			entries[count] = entry;
		}
		count++;
	}
	return count;
}

/* In both waits, a signal or a time beyond the range of poll() ends the wait early, which is
 * allowed. */
static void client_wait(void *context, uint64_t until_us)
{
	omnimodbus_pollfd entry;
	os_nfds_t count = (os_nfds_t)omnimodbus_tcp_poll_entries(context, &entry, 1U);

	(void)os_poll(&entry, count, system_poll_timeout(until_us));
}

static void tcp_close(void *context, size_t channel)
{
	struct omnimodbus_tcp *tcp = context;
	struct omnimodbus_tcp_slot *slot = slot_of(tcp, channel);

	if (tcp->connecting) {
		/* This address did not answer in time, so the next attempt begins with another. */
		take_next_address(tcp);
	}
	tcp->connecting = false;
	slot->entry.events = 0;
	close_socket(&slot->entry.fd);
}

static const struct omnimodbus_transport_ops client_ops = {
	.now_us = system_now_us,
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
typedef char
	slot_is_one_entry[sizeof(struct omnimodbus_tcp_slot) == sizeof(omnimodbus_pollfd) ? 1 : -1];

static int poll_slots(struct omnimodbus_tcp *tcp, int timeout)
{
	/* Not &tcp->slots[0].entry: a C library that checks sizes takes that for one entry. */
	return os_poll((omnimodbus_pollfd *)(void *)tcp->slots, (os_nfds_t)tcp->slot_count,
		       timeout);
}

/* Listens on the address of the server. Returns 0 or an errno value; then there is no socket. */
static int begin_listen(struct omnimodbus_tcp *tcp)
{
	union os_address address;
	os_socklen_t length = to_system_address(&tcp->addresses[0], &address);
	int *descriptor = &slot_of(tcp, OMNIMODBUS_LISTENER)->entry.fd;
	const int on = 1;
	int error;

#ifdef OS_POLL_MAX
	/* Zephyr counts only open sockets, so the check below would not see this. */
	if (tcp->slot_count > OS_POLL_MAX) {
		return ENOMEM;
	}
#endif
	*descriptor = os_socket(address.any.sa_family, OS_SOCK_STREAM, OS_IPPROTO_TCP);
	if (*descriptor < 0) {
		*descriptor = NO_SOCKET;
		return errno;
	}
	error = set_options(*descriptor);
	/* Without it, the server cannot start again while the system still keeps a connection that
	 * it closed (MTG 4.3.2). */
	(void)os_setsockopt(*descriptor, OS_SOL_SOCKET, OS_SO_REUSEADDR, &on, sizeof(on));
	/* Otherwise IPv4 clients have an IPv6 form of their address, which a filter may miss. */
	if (error == 0 && address.any.sa_family == OS_AF_INET6 &&
	    os_setsockopt(*descriptor, OS_IPPROTO_IPV6, OS_IPV6_V6ONLY, &on, sizeof(on)) != 0) {
		error = errno;
	}
	if (error == 0 && (os_bind(*descriptor, &address.any, length) != 0 ||
			   os_listen(*descriptor, OS_SOMAXCONN) != 0)) {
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

static enum omnimodbus_result server_open(void *context)
{
	int error;

	if (slot_of(context, OMNIMODBUS_LISTENER)->entry.fd != NO_SOCKET) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	error = begin_listen(context);
	return error == 0 ? OMNIMODBUS_OK : system_error(context, error);
}

/* Stores an address of the system; false for any other family. */
static bool from_system_address(const union os_address *from, struct omnimodbus_address *to)
{
	*to = (struct omnimodbus_address){0};
	if (from->any.sa_family == OS_AF_INET) {
		memcpy(to->bytes, &from->v4.sin_addr, sizeof(from->v4.sin_addr));
		to->port = os_ntohs(from->v4.sin_port);
		to->family = 4U;
		return true;
	}
	if (from->any.sa_family == OS_AF_INET6) {
		memcpy(to->bytes, &from->v6.sin6_addr, sizeof(from->v6.sin6_addr));
		to->port = os_ntohs(from->v6.sin6_port);
		to->scope = from->v6.sin6_scope_id;
		to->family = 6U;
		return true;
	}
	return false;
}

static enum omnimodbus_result accept_error(struct omnimodbus_tcp *tcp, int error)
{
	switch (error) {
	case EAGAIN:
#if EWOULDBLOCK != EAGAIN
	case EWOULDBLOCK:
#endif
	case EINTR:
	case ECONNABORTED: /* the client gave up in the meantime */
		return OMNIMODBUS_PENDING;
	case EBADF:
	case EINVAL:
	case ENOTSOCK:
		return system_error(tcp, error); /* this socket does not listen any more */
	default:
		/* No descriptor or memory, or a fault of the network, which Linux reports here. The
		 * pause also keeps an unknown lasting error from being asked for without end. */
		return OMNIMODBUS_ERROR_BUSY;
	}
}

static enum omnimodbus_result server_accept(void *context, struct omnimodbus_address *peer)
{
	struct omnimodbus_tcp *tcp = context;
	union os_address address = {.v6 = {0}};
	os_socklen_t length = sizeof(address);
	int descriptor =
		os_accept(slot_of(tcp, OMNIMODBUS_LISTENER)->entry.fd, &address.any, &length);

	if (descriptor < 0) {
		return accept_error(tcp, errno);
	}
	/* Some systems give no address for a client that has already gone. */
	if (set_options(descriptor) != 0 || !from_system_address(&address, peer)) {
		(void)os_close(descriptor);
		return OMNIMODBUS_PENDING;
	}
	tcp->accepted = descriptor;
	return OMNIMODBUS_OK;
}

static void server_assign(void *context, size_t channel)
{
	struct omnimodbus_tcp *tcp = context;

	tcp->slots[channel].entry = (omnimodbus_pollfd){.fd = tcp->accepted};
	tcp->accepted = NO_SOCKET;
}

static void server_reject(void *context)
{
	close_socket(&((struct omnimodbus_tcp *)context)->accepted);
}

/* poll() ignores a negative descriptor (POSIX, poll). This function makes one of the descriptor of
 * each slot without a wanted event, and in a second call the descriptor again. NO_SOCKET stays. */
static void hide_or_show_unwanted(struct omnimodbus_tcp *tcp)
{
	for (size_t i = 0U; i < tcp->slot_count; i++) {
		omnimodbus_pollfd *entry = &tcp->slots[i].entry;

		if (entry->events == 0) {
			entry->fd = 2 * NO_SOCKET - entry->fd;
		}
	}
}

static void server_wait(void *context, uint64_t until_us)
{
	hide_or_show_unwanted(context);
	(void)poll_slots(context, system_poll_timeout(until_us));
	hide_or_show_unwanted(context);
}

static const struct omnimodbus_transport_ops server_ops = {
	.now_us = system_now_us,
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

uint16_t omnimodbus_tcp_port(const struct omnimodbus_tcp *tcp)
{
	union os_address address = {.v6 = {0}};
	os_socklen_t length = sizeof(address);
	struct omnimodbus_address found;

	if (tcp->transport.ops != &server_ops ||
	    os_getsockname(tcp->slots[tcp->slot_count - 1U].entry.fd, &address.any, &length) != 0 ||
	    !from_system_address(&address, &found)) {
		return 0U;
	}
	return found.port;
}

/* Preparation: the addresses */

/* Reads an address in numbers without an interface. */
static bool get_numeric(const char *text, struct omnimodbus_address *address)
{
	*address = (struct omnimodbus_address){0};
	/* POSIX does not define an interface for inet_pton(), and some systems hide it in the
	 * address. */
	if (strchr(text, '%') != NULL) {
		return false;
	}
	if (os_inet_pton(OS_AF_INET, text, address->bytes) == 1) {
		address->family = 4U;
	} else if (os_inet_pton(OS_AF_INET6, text, address->bytes) == 1) {
		address->family = 6U;
	}
	return address->family != 0U;
}

#if !defined(__ZEPHYR__) || defined(CONFIG_DNS_RESOLVER)
/* Adds an address of a host. More than there is room for are left out. */
static void add_address(struct omnimodbus_tcp *tcp, const union os_address *from, uint16_t port)
{
	struct omnimodbus_address address;

	if (tcp->address_count < OMNIMODBUS_TCP_ADDRESSES && from_system_address(from, &address)) {
		address.port = port;
		tcp->addresses[tcp->address_count] = address;
		tcp->address_count++;
	}
}
#endif

#ifdef __ZEPHYR__

/* The number of a network interface from its number or its name; 0 when there is none. */
static uint8_t find_interface(const char *text)
{
	int number = 0;

	for (size_t i = 0U; text[i] >= '0' && text[i] <= '9' && i < 3U; i++) {
		number = number * 10 + (text[i] - '0');
		if (text[i + 1U] == '\0' && number <= UINT8_MAX &&
		    net_if_get_by_index(number) != NULL) {
			return (uint8_t)number;
		}
	}
#ifdef CONFIG_NET_INTERFACE_NAME
	/* net_if_get_by_name() also takes the beginning of a name. */
	for (int index = 1; index <= UINT8_MAX; index++) {
		char name[CONFIG_NET_INTERFACE_NAME_LEN + 1] = {0};
		struct net_if *interface = net_if_get_by_index(index);

		if (interface == NULL) {
			break;
		}
		if (net_if_get_name(interface, name, sizeof(name)) > 0 && strcmp(name, text) == 0) {
			return (uint8_t)index;
		}
	}
#endif
	return 0U;
}

/* An IPv6 address in numbers with its interface, such as fe80::1%eth0. */
static enum omnimodbus_result look_up_scoped(struct omnimodbus_tcp *tcp, const char *text,
					     uint16_t port)
{
	char address[sizeof("ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255")];
	size_t length = strcspn(text, "%");
	struct omnimodbus_address *to = &tcp->addresses[0];

	if (text[length] == '\0' || length >= sizeof(address)) {
		return OMNIMODBUS_ERROR_HOST;
	}
	memcpy(address, text, length);
	address[length] = '\0';
	if (!get_numeric(address, to) || to->family != 6U) {
		return OMNIMODBUS_ERROR_HOST;
	}
	to->scope = find_interface(&text[length + 1U]);
	to->port = port;
	tcp->address_count = 1U;
	return to->scope != 0U ? OMNIMODBUS_OK : OMNIMODBUS_ERROR_HOST;
}

#ifdef CONFIG_DNS_RESOLVER

/* How long to wait for an answer. A question or its answer can get lost, so it is asked twice, for
 * each family: together about 5 s. */
static const int32_t lookup_ms[] = {1000, 1500};

struct lookup {
	struct omnimodbus_tcp *tcp;
	uint16_t port;
	bool answered;
	struct k_sem done;
};

/* Runs in a thread of the resolver, once for each address and once at the end. */
static void take_answer(enum dns_resolve_status status, struct dns_addrinfo *info, void *user_data)
{
	struct lookup *lookup = user_data;
	union os_address address = {.v6 = {0}};

	if (status == DNS_EAI_INPROGRESS && info != NULL) {
		memcpy(&address, &info->ai_addr_storage,
		       MIN(sizeof(address), sizeof(info->ai_addr_storage)));
		add_address(lookup->tcp, &address, lookup->port);
		return;
	}
	lookup->answered = status != DNS_EAI_CANCELED;
	k_sem_give(&lookup->done);
}

/* Asks once for the addresses of one family. Zephyr's getaddrinfo() would take memory from the heap. */
static enum omnimodbus_result ask_for(struct lookup *lookup, const char *host,
				      enum dns_query_type type, int32_t time_ms)
{
	uint16_t id = 0U;
	int error;

	lookup->answered = false;
	k_sem_init(&lookup->done, 0, 1);
	error = dns_get_addr_info(host, type, &id, take_answer, lookup, time_ms);
	if (error == 0) {
		/* The resolver ends the query itself; if it is late, it is cancelled. Both call
		 * take_answer() for the last time, under the resolver's lock, and then release the
		 * query (resolve.c of 4.5.0, see doc/design.md, section 12). Only after that may
		 * this function return, because the resolver uses its memory until then. A loop,
		 * because another query can have the same id and name (the id is always 0 for
		 * .local) and be cancelled first. */
		while (k_sem_take(&lookup->done, K_MSEC(time_ms + 100)) != 0) {
			(void)dns_cancel_addr_info_with_name(host, type, id);
			time_ms = 0;
		}
		return OMNIMODBUS_OK;
	}
	switch (-error) {
	case EAFNOSUPPORT:
	case EPFNOSUPPORT:
	case EINVAL: /* not a possible name, or no name server */
	case ENOENT: /* no name server can be reached */
		lookup->answered = true;
		return OMNIMODBUS_OK;
	default:
		return system_error(lookup->tcp, -error);
	}
}

static enum omnimodbus_result look_up_name(struct omnimodbus_tcp *tcp, const char *host,
					   uint16_t port)
{
	static const enum dns_query_type types[] = {
		IF_ENABLED(CONFIG_NET_IPV4, (DNS_QUERY_TYPE_A,))
		IF_ENABLED(CONFIG_NET_IPV6, (DNS_QUERY_TYPE_AAAA,))
	};
	struct lookup lookup = {.tcp = tcp, .port = port};
	bool answered[ARRAY_SIZE(types)] = {false};

	for (size_t turn = 0U; turn < ARRAY_SIZE(lookup_ms); turn++) {
		for (size_t i = 0U; i < ARRAY_SIZE(types); i++) {
			enum omnimodbus_result result = OMNIMODBUS_OK;

			if (!answered[i]) {
				result = ask_for(&lookup, host, types[i], lookup_ms[turn]);
				answered[i] = lookup.answered;
			}
			if (result != OMNIMODBUS_OK && tcp->address_count == 0U) {
				return result;
			}
		}
		if (tcp->address_count > 0U) {
			return OMNIMODBUS_OK;
		}
	}
	return OMNIMODBUS_ERROR_HOST;
}

#else

static enum omnimodbus_result look_up_name(struct omnimodbus_tcp *tcp, const char *host,
					   uint16_t port)
{
	(void)tcp;
	(void)host;
	(void)port;
	return OMNIMODBUS_ERROR_HOST;
}

#endif /* CONFIG_DNS_RESOLVER */

#else /* POSIX */

static enum omnimodbus_result ask_system(struct omnimodbus_tcp *tcp, const char *host,
					 uint16_t port, int family, int flags)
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
		return OMNIMODBUS_ERROR_HOST;
	}
	for (const struct addrinfo *item = list; item != NULL; item = item->ai_next) {
		union os_address address = {.v6 = {0}};

		if (item->ai_addrlen <= sizeof(address)) {
			memcpy(&address, item->ai_addr, item->ai_addrlen);
			add_address(tcp, &address, port);
		}
	}
	freeaddrinfo(list);
	return tcp->address_count > 0U ? OMNIMODBUS_OK : OMNIMODBUS_ERROR_HOST;
}

/* An IPv6 address in numbers with its interface, such as fe80::1%eth0. */
static enum omnimodbus_result look_up_scoped(struct omnimodbus_tcp *tcp, const char *text,
					     uint16_t port)
{
	enum omnimodbus_result result;

	if (strchr(text, '%') == NULL) {
		return OMNIMODBUS_ERROR_HOST;
	}
	result = ask_system(tcp, text, port, AF_INET6, AI_NUMERICHOST);
	/* Not every system refuses an interface that does not exist. */
	return result == OMNIMODBUS_OK && tcp->addresses[0].scope == 0U ? OMNIMODBUS_ERROR_HOST
									: result;
}

static enum omnimodbus_result look_up_name(struct omnimodbus_tcp *tcp, const char *host,
					   uint16_t port)
{
	return ask_system(tcp, host, port, AF_UNSPEC, 0);
}

#endif

/* Stores an address in numbers, with its interface or without. OMNIMODBUS_ERROR_HOST: it is
 * none. */
static enum omnimodbus_result take_numeric(struct omnimodbus_tcp *tcp, const char *text,
					   uint16_t port)
{
	if (!get_numeric(text, &tcp->addresses[0])) {
		return look_up_scoped(tcp, text, port);
	}
	tcp->addresses[0].port = port;
	tcp->address_count = 1U;
	return OMNIMODBUS_OK;
}

/* An object without a socket. Without the functions of a transport, omnimodbus_client_open() and
 * omnimodbus_server_open() refuse it. */
static void prepare(struct omnimodbus_tcp *tcp)
{
	*tcp = (struct omnimodbus_tcp){
		.transport = {.context = tcp, .framing = OMNIMODBUS_FRAMING_TCP},
		.client_slot = {{.fd = NO_SOCKET}},
		.accepted = NO_SOCKET,
	};
}

enum omnimodbus_result omnimodbus_tcp_client(struct omnimodbus_tcp *tcp, const char *host,
					     uint16_t port)
{
	enum omnimodbus_result result;

	if (tcp == NULL) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	prepare(tcp);
	if (host == NULL || host[0] == '\0' || port == 0U) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	result = take_numeric(tcp, host, port);
	/* No name has a colon or a percent sign, and Zephyr would take a port from it. */
	if (result == OMNIMODBUS_ERROR_HOST && strpbrk(host, ":%") == NULL) {
		result = look_up_name(tcp, host, port);
	}
	if (result == OMNIMODBUS_OK) {
		tcp->transport.ops = &client_ops;
		tcp->transport.channel_count = 1U;
		tcp->slots = &tcp->client_slot;
		tcp->slot_count = 1U;
	}
	return result;
}

enum omnimodbus_result omnimodbus_tcp_server(struct omnimodbus_tcp *tcp, const char *address,
					     uint16_t port, struct omnimodbus_tcp_slot *slots,
					     size_t slot_count)
{
	enum omnimodbus_result result;

	if (tcp == NULL) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	prepare(tcp);
	if (address == NULL || slots == NULL || slot_count < 2U) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	/* Not a name, and nothing else that the system takes for an address, such as "0" for all. */
	result = take_numeric(tcp, address, port);
	if (result == OMNIMODBUS_ERROR_HOST) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	for (size_t i = 0U; i < slot_count; i++) {
		slots[i].entry = (omnimodbus_pollfd){.fd = NO_SOCKET};
	}
	tcp->transport.ops = &server_ops;
	tcp->transport.channel_count = slot_count - 1U;
	tcp->slots = slots;
	tcp->slot_count = slot_count;
	return OMNIMODBUS_OK;
}
