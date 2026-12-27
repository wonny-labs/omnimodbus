/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The TCP transport on real sockets of the loopback interface. The other end runs in the same
 * thread, between the steps of the client: this works only because no step waits.
 */
#define _POSIX_C_SOURCE 200809L

#include "check.h"
#include "loopback.h"
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <omnimodbus/client.h>
#include <omnimodbus/tcp.h>

static struct omnimodbus_tcp tcp;
static struct omnimodbus_client client;
static uint16_t value;

static uint64_t now_us(void)
{
	return tcp.transport.ops->now_us(tcp.transport.context);
}

static void start_read(uint16_t address)
{
	const struct omnimodbus_request request = {.unit = OMNIMODBUS_UNIT_TCP,
						   .function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						   .address = address,
						   .quantity = 1,
						   .registers = &value};

	value = 0x7777U;
	CHECK_INT(omnimodbus_client_start(&client, &request), OMNIMODBUS_OK);
}

/* An event loop of the application: steps until the result is there, or until the listener or peer
 * has something to receive. Uses poll(), not the wait of the transport (API-4). */
static enum omnimodbus_result run_until(int other)
{
	enum omnimodbus_result result;

	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		struct pollfd entries[2] = {{.fd = other, .events = POLLIN}};
		uint64_t deadline = omnimodbus_client_deadline(&client);
		uint64_t now = now_us();
		size_t count = omnimodbus_tcp_poll_entries(&tcp, &entries[1], 1U);
		int timeout = deadline > now ? (int)((deadline - now) / 1000U + 1U) : 0;

		CHECK(count <= 1U);
		loopback_require(poll(entries, (nfds_t)(1U + count), timeout) >= 0, "poll");
		if ((entries[0].revents & (POLLIN | POLLHUP)) != 0) {
			break;
		}
	}
	return result;
}

/* Answers the request that waits: the register is its address. */
static void answer(int peer)
{
	uint8_t frame[12];
	uint8_t reply[11] = {0, 0, 0, 0, 0, 5, 0, 3, 2};

	CHECK(loopback_receive(peer, frame, sizeof(frame)));
	memcpy(reply, frame, 2);
	reply[6] = frame[6];
	memcpy(&reply[9], &frame[8], 2);
	loopback_require(send(peer, reply, sizeof(reply), 0) == (ssize_t)sizeof(reply), "send");
}

/* One request on a connection that is open, or that the listener takes first. */
static void exchange(int listener, int *peer, uint16_t address)
{
	start_read(address);
	if (*peer < 0) {
		CHECK_INT(run_until(listener), OMNIMODBUS_PENDING);
		*peer = loopback_accept(listener);
	}
	CHECK_INT(run_until(*peer), OMNIMODBUS_PENDING);
	answer(*peer);
	CHECK_INT(run_until(-1), OMNIMODBUS_OK);
	CHECK_INT(value, address);
}

static void open_client(const char *host, uint16_t port,
			const struct omnimodbus_client_settings *settings)
{
	CHECK_INT(omnimodbus_tcp_client(&tcp, host, port), OMNIMODBUS_OK);
	client = (struct omnimodbus_client){0};
	CHECK_INT(omnimodbus_client_open(&client, &tcp.transport, settings), OMNIMODBUS_OK);
}

static void wrong_arguments_are_refused(void)
{
	char name[301];

	CHECK_INT(omnimodbus_tcp_client(NULL, "127.0.0.1", 502), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_tcp_client(&tcp, NULL, 502), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_tcp_client(&tcp, "", 502), OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_tcp_client(&tcp, "127.0.0.1", 0), OMNIMODBUS_ERROR_ARGUMENT);
	/* Longer than a host name can be, so that no server is asked. */
	memset(name, 'a', sizeof(name) - 1U);
	name[sizeof(name) - 1U] = '\0';
	CHECK_INT(omnimodbus_tcp_client(&tcp, name, 502), OMNIMODBUS_ERROR_HOST);
}

/* A program that does not look at the result gets an error again, not a crash. */
static void a_failed_preparation_cannot_be_opened(void)
{
	char name[301];
	omnimodbus_pollfd entry;

	memset(name, 'a', sizeof(name) - 1U);
	name[sizeof(name) - 1U] = '\0';
	for (unsigned int i = 0U; i < 2U; i++) {
		CHECK_INT(omnimodbus_tcp_client(&tcp, "127.0.0.1", 502), OMNIMODBUS_OK);
		CHECK(omnimodbus_tcp_client(&tcp, i == 0U ? name : "", 502) != OMNIMODBUS_OK);
		CHECK(tcp.transport.ops == NULL);
		CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, &entry, 1), 0);
		client = (struct omnimodbus_client){0};
		CHECK_INT(omnimodbus_client_open(&client, &tcp.transport, NULL),
			  OMNIMODBUS_ERROR_ARGUMENT);
	}
}

/* The loop of a program must sleep while a connection comes up that no request waits for. */
static void an_idle_client_gives_the_event_loop_nothing_to_do(void)
{
	uint16_t port = 0U;
	int listener = loopback_listen(AF_INET, &port, 4);
	int peer = -1;
	omnimodbus_pollfd entry;

	open_client("127.0.0.1", port, NULL);
	CHECK(tcp.connecting);
	CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, &entry, 1), 0);
	CHECK(omnimodbus_client_deadline(&client) == OMNIMODBUS_NEVER);
	/* A request then waits for the connection. */
	exchange(listener, &peer, 7);
	CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, &entry, 1), 0);
	omnimodbus_client_close(&client);
	(void)close(peer);
	(void)close(listener);
}

/* TCP-1. A name reaches a server that listens on only one of its addresses. */
static void connects_by_address_and_by_name(void)
{
	static const struct {
		const char *host;
		int family;
	} servers[] = {
		{"127.0.0.1", AF_INET},
		{"::1", AF_INET6},
		{"localhost", AF_INET},
	};

	for (size_t i = 0U; i < sizeof(servers) / sizeof(servers[0]); i++) {
		uint16_t port = 0U;
		int listener;
		int peer = -1;

		if (servers[i].family == AF_INET6 && !loopback_has_ipv6()) {
			printf("       (IPv6 skipped: this system has none)\n");
			continue;
		}
		listener = loopback_listen(servers[i].family, &port, 4);
		open_client(servers[i].host, port, NULL);
		exchange(listener, &peer, 0x0102);
		exchange(listener, &peer, 0x0304);
		omnimodbus_client_close(&client);
		(void)close(peer);
		(void)close(listener);
	}
}

/* A port where nobody listens. */
static uint16_t free_port(void)
{
	uint16_t port = 0U;

	(void)close(loopback_listen(AF_INET, &port, 1));
	return port;
}

/* Some systems report a refusal on the loopback interface at once, and others a moment later. */
static void check_refused(const char *host, uint16_t port)
{
	enum omnimodbus_result result;

	CHECK_INT(omnimodbus_tcp_client(&tcp, host, port), OMNIMODBUS_OK);
	client = (struct omnimodbus_client){0};
	result = omnimodbus_client_open(&client, &tcp.transport, NULL);
	if (result == OMNIMODBUS_OK) {
		start_read(1);
		result = run_until(-1);
	}
	CHECK_INT(result, OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(tcp.transport.system_error, ECONNREFUSED);
	omnimodbus_client_close(&client);
}

static void a_refused_connection_tells_the_reason(void)
{
	check_refused("127.0.0.1", free_port());
}

static void the_client_connects_again_after_the_server_closed(void)
{
	uint16_t port = 0U;
	int listener = loopback_listen(AF_INET, &port, 4);
	int peer = -1;

	open_client("127.0.0.1", port,
		    &(const struct omnimodbus_client_settings){.reconnect = true});
	exchange(listener, &peer, 1);
	(void)close(peer);
	peer = -1;
	/* The end of the connection may need a moment to arrive. */
	(void)poll(NULL, 0, 20);
	exchange(listener, &peer, 2);
	(void)close(peer);
	(void)close(listener);
	(void)poll(NULL, 0, 20);
	start_read(3);
	CHECK_INT(run_until(-1), OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(tcp.transport.system_error, ECONNREFUSED);

	listener = loopback_listen(AF_INET, &port, 4);
	peer = -1;
	exchange(listener, &peer, 4);
	omnimodbus_client_close(&client);
	(void)close(peer);
	(void)close(listener);
}

/* Opens the transport itself and returns the socket of the other end. */
static int open_transport(void)
{
	uint16_t port = 0U;
	int listener = loopback_listen(AF_INET, &port, 4);
	int peer;
	enum omnimodbus_result result;

	CHECK_INT(omnimodbus_tcp_client(&tcp, "127.0.0.1", port), OMNIMODBUS_OK);
	tcp.transport.ops->want(&tcp, 0, OMNIMODBUS_WANT_RECEIVE);
	while ((result = tcp.transport.ops->open(&tcp)) == OMNIMODBUS_PENDING) {
		tcp.transport.ops->wait(&tcp, now_us() + 1000000U);
	}
	CHECK_INT(result, OMNIMODBUS_OK);
	peer = loopback_accept(listener);
	(void)close(listener);
	return peer;
}

/* The peer closes with a reset, and the program goes on: no signal ends it. */
static void a_reset_connection_is_a_closed_one(void)
{
	const struct linger reset = {.l_onoff = 1, .l_linger = 0};
	int peer = open_transport();
	uint8_t bytes[8] = {0};
	struct omnimodbus_received received;
	size_t count;
	enum omnimodbus_result result = OMNIMODBUS_OK;

	(void)setsockopt(peer, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset));
	(void)close(peer);
	(void)poll(NULL, 0, 20);
	CHECK_INT(tcp.transport.ops->receive(&tcp, 0, bytes, sizeof(bytes), &received),
		  OMNIMODBUS_ERROR_CLOSED);
	for (int i = 0; i < 10 && result == OMNIMODBUS_OK; i++) {
		result = tcp.transport.ops->send(&tcp, 0, bytes, sizeof(bytes), &count);
	}
	CHECK_INT(result, OMNIMODBUS_ERROR_CLOSED);
	tcp.transport.ops->close(&tcp, 0);
	tcp.transport.ops->close(&tcp, 0);
}

static void a_full_or_empty_socket_does_not_wait(void)
{
	int peer = open_transport();
	uint8_t bytes[4096] = {0};
	struct omnimodbus_received received = {.count = 99};
	size_t count = 1U;
	size_t sent = 0U;

	CHECK_INT(tcp.transport.ops->receive(&tcp, 0, bytes, sizeof(bytes), &received),
		  OMNIMODBUS_OK);
	CHECK_INT(received.count, 0);
	/* The peer reads nothing, so the buffers of the system fill up. */
	while (count > 0U && sent < 100000000U) {
		CHECK_INT(tcp.transport.ops->send(&tcp, 0, bytes, sizeof(bytes), &count),
			  OMNIMODBUS_OK);
		sent += count;
	}
	CHECK_INT(count, 0);
	CHECK(tcp.transport.ops->sent(&tcp, 0));
	tcp.transport.ops->close(&tcp, 0);
	(void)close(peer);
}

static uint64_t time_of_wait(uint64_t limit_us)
{
	uint64_t start = now_us();

	tcp.transport.ops->wait(&tcp, start + limit_us);
	return now_us() - start;
}

static void a_wait_ends_with_the_event_or_the_time(void)
{
	int peer = open_transport();
	omnimodbus_pollfd entry;

	tcp.transport.ops->want(&tcp, 0, OMNIMODBUS_WANT_RECEIVE);
	CHECK(time_of_wait(30000U) >= 30000U);
	CHECK(time_of_wait(500U) >= 500U); /* less than one millisecond of poll() */
	loopback_require(send(peer, "x", 1, 0) == 1, "send");
	CHECK(time_of_wait(5000000U) < 4000000U);
	CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, &entry, 1), 1);
	CHECK_INT(entry.events, POLLIN);
	CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, NULL, 0), 1);

	tcp.transport.ops->want(&tcp, 0, OMNIMODBUS_WANT_RECEIVE | OMNIMODBUS_WANT_SEND);
	CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, &entry, 1), 1);
	CHECK_INT(entry.events, POLLIN | POLLOUT);
	CHECK(time_of_wait(5000000U) < 4000000U);

	/* poll() reports a closed peer also without a wanted event, so there must be no entry. */
	tcp.transport.ops->want(&tcp, 0, 0U);
	(void)close(peer);
	CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, &entry, 1), 0);
	CHECK(time_of_wait(30000U) >= 30000U);
	tcp.transport.ops->want(&tcp, 0, OMNIMODBUS_WANT_RECEIVE);
	tcp.transport.ops->close(&tcp, 0);
	CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, &entry, 1), 0);
}

/* MTG 4.3.2 for the last two. */
static void the_socket_has_its_options(void)
{
	int peer = open_transport();
	omnimodbus_pollfd entry = {.fd = -1};
	int option = 0;
	socklen_t length = sizeof(option);

	tcp.transport.ops->want(&tcp, 0, OMNIMODBUS_WANT_RECEIVE);
	CHECK_INT(omnimodbus_tcp_poll_entries(&tcp, &entry, 1), 1);
	CHECK((fcntl(entry.fd, F_GETFL) & O_NONBLOCK) != 0);
	CHECK((fcntl(entry.fd, F_GETFD) & FD_CLOEXEC) != 0);
	CHECK_INT(getsockopt(entry.fd, IPPROTO_TCP, TCP_NODELAY, &option, &length), 0);
	CHECK(option != 0);
	option = 0;
	CHECK_INT(getsockopt(entry.fd, SOL_SOCKET, SO_KEEPALIVE, &option, &length), 0);
	CHECK(option != 0);
	tcp.transport.ops->close(&tcp, 0);
	(void)close(peer);
}

static int lowest_free_descriptor(void)
{
	int descriptor = dup(0);

	(void)close(descriptor);
	return descriptor;
}

static void no_socket_is_left_open(void)
{
	uint16_t port = 0U;
	int listener = loopback_listen(AF_INET, &port, 4);
	int before = lowest_free_descriptor();
	uint16_t refused = free_port();

	for (unsigned int i = 0U; i < 5U; i++) {
		int peer = -1;

		open_client("127.0.0.1", port, NULL);
		exchange(listener, &peer, 1);
		omnimodbus_client_close(&client);
		(void)close(peer);
		/* Fails at once: a link-local address needs its interface. */
		CHECK_INT(omnimodbus_tcp_client(&tcp, "fe80::1", port), OMNIMODBUS_OK);
		client = (struct omnimodbus_client){0};
		CHECK_INT(omnimodbus_client_open(&client, &tcp.transport, NULL),
			  OMNIMODBUS_ERROR_SYSTEM);
		/* Refused on both addresses. */
		check_refused("localhost", refused);
	}
	CHECK_INT(lowest_free_descriptor(), before);
	(void)close(listener);
}

/* An open client goes on when a program opens it once more, while it connects and later. */
static void a_second_open_is_refused_and_the_client_goes_on(void)
{
	uint16_t port = 0U;
	int listener = loopback_listen(AF_INET, &port, 4);
	int before = lowest_free_descriptor();
	int peer = -1;

	open_client("127.0.0.1", port, NULL);
	CHECK(tcp.connecting);
	CHECK_INT(omnimodbus_client_open(&client, &tcp.transport, NULL), OMNIMODBUS_ERROR_ARGUMENT);
	exchange(listener, &peer, 1);
	CHECK_INT(omnimodbus_client_open(&client, &tcp.transport, NULL), OMNIMODBUS_ERROR_ARGUMENT);
	exchange(listener, &peer, 2);
	omnimodbus_client_close(&client);
	(void)close(peer);
	CHECK_INT(lowest_free_descriptor(), before);
	(void)close(listener);
}

/* A transport serves one client. Another one must not take the connection away, and its close must
 * not end it. */
static void check_that_others_are_refused(void)
{
	const struct omnimodbus_client_settings settings[] = {{0}, {.reconnect = true}};

	for (unsigned int i = 0U; i < 2U; i++) {
		struct omnimodbus_client other = {0};

		CHECK_INT(omnimodbus_client_open(&other, &tcp.transport, &settings[i]),
			  OMNIMODBUS_ERROR_ARGUMENT);
		omnimodbus_client_close(&other);
	}
}

static void a_second_client_on_an_open_transport_gets_an_error(void)
{
	uint16_t port = 0U;
	int listener = loopback_listen(AF_INET, &port, 4);
	int before = lowest_free_descriptor();
	int peer = -1;

	open_client("127.0.0.1", port,
		    &(const struct omnimodbus_client_settings){.reconnect = true});
	CHECK(tcp.connecting);
	check_that_others_are_refused();
	exchange(listener, &peer, 1);
	check_that_others_are_refused();
	exchange(listener, &peer, 2);
	/* Lost, and not connected again yet. */
	start_read(3);
	CHECK_INT(run_until(peer), OMNIMODBUS_PENDING);
	(void)close(peer);
	peer = -1;
	CHECK_INT(run_until(-1), OMNIMODBUS_ERROR_CLOSED);
	check_that_others_are_refused();
	exchange(listener, &peer, 4);
	omnimodbus_client_close(&client);
	(void)close(peer);
	CHECK_INT(lowest_free_descriptor(), before);
	(void)close(listener);
}

/* The client gives up an attempt when its time is over. */
static void an_attempt_that_was_given_up_moves_on_to_the_next_address(void)
{
	uint16_t ports[2] = {0U, 0U};
	int listeners[2];
	enum omnimodbus_result result;

	for (unsigned int i = 0U; i < 2U; i++) {
		listeners[i] = loopback_listen(AF_INET, &ports[i], 4);
	}
	CHECK_INT(omnimodbus_tcp_client(&tcp, "127.0.0.1", ports[0]), OMNIMODBUS_OK);
	tcp.addresses[1] = tcp.addresses[0];
	tcp.addresses[1].port = ports[1];
	tcp.address_count = 2U;
	CHECK_INT(tcp.transport.ops->open(&tcp), OMNIMODBUS_PENDING);
	tcp.transport.ops->close(&tcp, 0);
	tcp.transport.ops->want(&tcp, 0, OMNIMODBUS_WANT_SEND);
	while ((result = tcp.transport.ops->open(&tcp)) == OMNIMODBUS_PENDING) {
		tcp.transport.ops->wait(&tcp, now_us() + 1000000U);
	}
	CHECK_INT(result, OMNIMODBUS_OK);
	(void)close(loopback_accept(listeners[1]));
	tcp.transport.ops->close(&tcp, 0);
	(void)close(listeners[0]);
	(void)close(listeners[1]);
}

#define FILLERS 300

/* A listener whose queue is full does not answer, like a device that is switched off. */
static void a_silent_address_ends_in_time_and_the_next_try_takes_the_other(void)
{
	static int fillers[FILLERS];
	int count = 0;
	uint16_t port = 0U;
	uint16_t good_port = 0U;
	int full = loopback_listen(AF_INET, &port, 0);
	int listener = loopback_listen(AF_INET, &good_port, 4);
	int peer = -1;
	bool silent = false;
	uint64_t start;

	while (count < FILLERS && !silent) {
		struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};
		struct pollfd entry = {.events = POLLOUT};

		(void)inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
		entry.fd = socket(AF_INET, SOCK_STREAM, 0);
		loopback_require(entry.fd >= 0, "socket");
		fillers[count++] = entry.fd;
		(void)fcntl(entry.fd, F_SETFL, O_NONBLOCK);
		(void)connect(entry.fd, (struct sockaddr *)&address, sizeof(address));
		silent = poll(&entry, 1, 50) == 0;
	}
	if (!silent) {
		printf("       (skipped: this system answers for a full queue)\n");
	} else {
		CHECK_INT(omnimodbus_tcp_client(&tcp, "127.0.0.1", port), OMNIMODBUS_OK);
		tcp.addresses[1] = tcp.addresses[0];
		tcp.addresses[1].port = good_port;
		tcp.address_count = 2U;
		client = (struct omnimodbus_client){0};
		CHECK_INT(omnimodbus_client_open(&client, &tcp.transport,
						 &(const struct omnimodbus_client_settings){
							 .connect_ms = 60, .reconnect = true}),
			  OMNIMODBUS_OK);
		start_read(1);
		start = now_us();
		CHECK_INT(run_until(-1), OMNIMODBUS_ERROR_TIMEOUT);
		CHECK(now_us() - start >= 60000U && now_us() - start < 5000000U);
		exchange(listener, &peer, 2);
		omnimodbus_client_close(&client);
		(void)close(peer);
	}
	while (count > 0) {
		(void)close(fillers[--count]);
	}
	(void)close(full);
	(void)close(listener);
}

int main(void)
{
	RUN(wrong_arguments_are_refused);
	RUN(a_failed_preparation_cannot_be_opened);
	RUN(an_idle_client_gives_the_event_loop_nothing_to_do);
	RUN(connects_by_address_and_by_name);
	RUN(a_refused_connection_tells_the_reason);
	RUN(the_client_connects_again_after_the_server_closed);
	RUN(a_reset_connection_is_a_closed_one);
	RUN(a_full_or_empty_socket_does_not_wait);
	RUN(a_wait_ends_with_the_event_or_the_time);
	RUN(the_socket_has_its_options);
	RUN(no_socket_is_left_open);
	RUN(a_second_open_is_refused_and_the_client_goes_on);
	RUN(a_second_client_on_an_open_transport_gets_an_error);
	RUN(an_attempt_that_was_given_up_moves_on_to_the_next_address);
	RUN(a_silent_address_ends_in_time_and_the_next_try_takes_the_other);
	return check_result();
}
