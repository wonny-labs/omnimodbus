/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server on real sockets of the loopback interface. The clients run in the same thread, between
 * the steps of the server: this works only because no step waits.
 */
#define _POSIX_C_SOURCE 200809L

#include "check.h"
#include "loopback.h"
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <omnimodbus/client.h>
#include <omnimodbus/server.h>
#include <omnimodbus/tcp.h>
#include <sys/resource.h>
#include <time.h>

#define MS          1000U
#define CONNECTIONS 3U
#define ENTRIES       (CONNECTIONS + 1U)
#define REGISTERS   200U

/* A server with everything that belongs to it, in one place that does not move. Register i of
 * server n holds 1000 * n + i. */
struct station {
	struct omnimodbus_tcp tcp;
	omnimodbus_pollfd entries[ENTRIES];
	struct omnimodbus_server server;
	struct omnimodbus_server_connection connections[CONNECTIONS];
	uint16_t registers[REGISTERS];
	struct omnimodbus_tables tables;
};

static struct station station;

static enum omnimodbus_result open_station(struct station *at, unsigned int number,
					   const char *address, uint16_t port,
					   struct omnimodbus_server_settings settings)
{
	enum omnimodbus_result result =
		omnimodbus_tcp_server(&at->tcp, address, port, at->entries, ENTRIES);

	CHECK_INT(result, OMNIMODBUS_OK);
	for (unsigned int i = 0U; i < REGISTERS; i++) {
		at->registers[i] = (uint16_t)(1000U * number + i);
	}
	at->tables =
		(struct omnimodbus_tables){.holding_registers = {at->registers, 0U, REGISTERS}};
	settings.callbacks = &omnimodbus_table_callbacks;
	settings.context = &at->tables;
	settings.connections = at->connections;
	settings.connection_count = CONNECTIONS;
	at->server = (struct omnimodbus_server){0};
	return omnimodbus_server_open(&at->server, &at->tcp.transport, &settings);
}

static void open_default(const char *address)
{
	CHECK_INT(open_station(&station, 1U, address, 0U, (struct omnimodbus_server_settings){0}),
		  OMNIMODBUS_OK);
	CHECK(omnimodbus_tcp_port(&station.tcp) != 0U);
}

static uint64_t now_us(void)
{
	struct timespec now = {0};

	(void)clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint64_t)now.tv_sec * 1000000U + (uint64_t)now.tv_nsec / 1000U;
}

/* Runs the server until nothing has happened for 10 ms. */
static void settle(void)
{
	uint64_t start;

	do {
		start = now_us();
		CHECK_INT(omnimodbus_server_run(&station.server, 10), OMNIMODBUS_OK);
	} while (now_us() - start < 10U * MS);
}

/* A plain socket as the client. The system completes the connection before the server takes it.
 * receive_buffer is 0 for the size that the system chooses. */
static int connect_to(uint16_t port, int receive_buffer)
{
	struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};
	int peer = socket(AF_INET, SOCK_STREAM, 0);

	loopback_require(peer >= 0, "socket");
	loopback_require(receive_buffer == 0 ||
				 setsockopt(peer, SOL_SOCKET, SO_RCVBUF, &receive_buffer,
					    sizeof(receive_buffer)) == 0,
			 "SO_RCVBUF");
	(void)inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
	loopback_require(connect(peer, (struct sockaddr *)&address, sizeof(address)) == 0,
			 "connect");
	return peer;
}

static int connect_here(void)
{
	return connect_to(omnimodbus_tcp_port(&station.tcp), 0);
}

static const uint8_t request[] = {0x0A, 0x0B, 0, 0, 0, 6, 1, 0x03, 0, 5, 0, 1};
static const uint8_t reply[] = {0x0A, 0x0B, 0, 0, 0, 5, 1, 0x03, 2, 0x03, 0xED}; /* 1005 */

static void check_exchange(int peer)
{
	uint8_t received[sizeof(reply)];

	loopback_require(send(peer, request, sizeof(request), 0) == (ssize_t)sizeof(request),
			 "send");
	settle();
	CHECK(loopback_receive(peer, received, sizeof(received)));
	CHECK_BYTES(received, reply, sizeof(reply));
}

/* Whether the server has closed the connection. */
static bool is_closed(int peer)
{
	struct pollfd entry = {.fd = peer, .events = POLLIN};
	uint8_t byte;

	return poll(&entry, 1, 1000) == 1 && recv(peer, &byte, 1, 0) <= 0;
}

/* SEC-5: no address and no short form of one stands for all addresses. */
static void wrong_arguments_are_refused(void)
{
	static const char *const bad[] = {NULL,        "",       "0",         "127.1",
					  "localhost", "1.2.3",  "127.0.0.1 ", "300.0.0.1",
					  "*",         ":::",    "%",          "127.0.0.1:502",
					  "nohost%lo", "::1%no-such-interface"};
	const struct omnimodbus_server_settings settings = {.callbacks =
								    &omnimodbus_table_callbacks,
							    .context = &station.tables,
							    .connections = station.connections,
							    .connection_count = CONNECTIONS};

	CHECK_INT(omnimodbus_tcp_server(NULL, "127.0.0.1", 0, station.entries, ENTRIES),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_tcp_server(&station.tcp, "127.0.0.1", 0, NULL, ENTRIES),
		  OMNIMODBUS_ERROR_ARGUMENT);
	/* One entry is for listening. */
	CHECK_INT(omnimodbus_tcp_server(&station.tcp, "127.0.0.1", 0, station.entries, 0),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_tcp_server(&station.tcp, "127.0.0.1", 0, station.entries, 1),
		  OMNIMODBUS_ERROR_ARGUMENT);
	for (size_t i = 0U; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK_INT(omnimodbus_tcp_server(&station.tcp, bad[i], 0, station.entries, ENTRIES),
			  OMNIMODBUS_ERROR_ARGUMENT);
		CHECK(station.tcp.transport.ops == NULL);
		CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0), 0);
		CHECK_INT(omnimodbus_tcp_port(&station.tcp), 0);
		station.server = (struct omnimodbus_server){0};
		CHECK_INT(omnimodbus_server_open(&station.server, &station.tcp.transport,
						 &settings),
			  OMNIMODBUS_ERROR_ARGUMENT);
	}
	/* As many clients as entries leave none for listening. */
	CHECK_INT(omnimodbus_tcp_server(&station.tcp, "127.0.0.1", 0, station.entries, CONNECTIONS),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_server_open(&station.server, &station.tcp.transport, &settings),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_server_step(&station.server), OMNIMODBUS_ERROR_ARGUMENT);
}

static struct omnimodbus_address seen;

static bool look_at_client(void *context, const struct omnimodbus_address *peer)
{
	(void)context;
	seen = *peer;
	return true;
}

/* TCP-1 and SEC-4: the client of this library, on both families. */
static void serves_ipv4_and_ipv6_and_knows_the_client(void)
{
	static const struct {
		const char *address;
		uint8_t family;
		uint8_t bytes[16];
	} hosts[] = {
		{"127.0.0.1", 4U, {127, 0, 0, 1}},
		{"::1", 6U, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}},
	};

	for (size_t i = 0U; i < sizeof(hosts) / sizeof(hosts[0]); i++) {
		struct omnimodbus_tcp tcp;
		struct omnimodbus_client client = {0};
		uint16_t values[2] = {0};
		const struct omnimodbus_request read = {.unit = OMNIMODBUS_UNIT_TCP,
							.function =
								OMNIMODBUS_READ_HOLDING_REGISTERS,
							.address = 20,
							.quantity = 2,
							.registers = values};
		enum omnimodbus_result result;

		if (hosts[i].family == 6U && !loopback_has_ipv6()) {
			printf("       (IPv6 skipped: this system has none)\n");
			continue;
		}
		memset(&seen, 0xEE, sizeof(seen));
		CHECK_INT(
			open_station(&station, 1U, hosts[i].address, 0U,
				     (struct omnimodbus_server_settings){.accept = look_at_client}),
			OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_tcp_client(&tcp, hosts[i].address,
						omnimodbus_tcp_port(&station.tcp)),
			  OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_client_open(&client, &tcp.transport, NULL), OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_client_start(&client, &read), OMNIMODBUS_OK);
		while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
			CHECK_INT(omnimodbus_server_run(&station.server, 1), OMNIMODBUS_OK);
		}
		CHECK_INT(result, OMNIMODBUS_OK);
		CHECK_INT(values[0], 1020);
		CHECK_INT(values[1], 1021);
		CHECK_INT(seen.family, hosts[i].family);
		CHECK_BYTES(seen.bytes, hosts[i].bytes, sizeof(seen.bytes));
		CHECK(seen.port != 0U);
		CHECK_INT(seen.scope, 0);
		omnimodbus_client_close(&client);
		omnimodbus_server_close(&station.server);
	}
}

static void a_port_that_is_in_use_is_an_error(void)
{
	uint16_t port = 0U;
	int other = loopback_listen(AF_INET, &port, 1);

	CHECK_INT(open_station(&station, 1U, "127.0.0.1", port,
			       (struct omnimodbus_server_settings){0}),
		  OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(station.tcp.transport.system_error, EADDRINUSE);
	CHECK_INT(omnimodbus_tcp_port(&station.tcp), 0);
	CHECK_INT(omnimodbus_server_run(&station.server, 0), OMNIMODBUS_ERROR_ARGUMENT);
	(void)close(other);
}

/* The system keeps a connection that the server closed for some minutes. The server can start again
 * on its port all the same. */
static void the_server_starts_again_on_the_same_port(void)
{
	uint16_t port;

	open_default("127.0.0.1");
	port = omnimodbus_tcp_port(&station.tcp);
	for (unsigned int i = 0U; i < 3U; i++) {
		int peer = connect_here();

		check_exchange(peer);
		omnimodbus_server_close(&station.server);
		CHECK_INT(omnimodbus_tcp_port(&station.tcp), 0);
		CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0), 0);
		CHECK(is_closed(peer));
		(void)close(peer);
		CHECK_INT(open_station(&station, 1U, "127.0.0.1", port,
				       (struct omnimodbus_server_settings){0}),
			  OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_tcp_port(&station.tcp), port);
	}
	omnimodbus_server_close(&station.server);
}

static int option_of(int descriptor, int level, int name)
{
	int option = 0;
	socklen_t length = sizeof(option);

	CHECK_INT(getsockopt(descriptor, level, name, &option, &length), 0);
	return option;
}

static void check_flags(int descriptor)
{
	CHECK((fcntl(descriptor, F_GETFL) & O_NONBLOCK) != 0);
	CHECK((fcntl(descriptor, F_GETFD) & FD_CLOEXEC) != 0);
}

/* MTG 4.3.2 for the last three. */
static void the_sockets_have_their_options(void)
{
	omnimodbus_pollfd entries[ENTRIES];
	int peer;

	open_default("127.0.0.1");
	peer = connect_here();
	settle();
	CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, entries, ENTRIES), 2);
	CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, entries, 1), 2);
	for (unsigned int i = 0U; i < 2U; i++) {
		CHECK_INT(entries[i].events, POLLIN);
		CHECK_INT(entries[i].revents, 0);
		check_flags(entries[i].fd);
	}
	CHECK(option_of(entries[0].fd, IPPROTO_TCP, TCP_NODELAY) != 0);
	CHECK(option_of(entries[0].fd, SOL_SOCKET, SO_KEEPALIVE) != 0);
	CHECK(option_of(entries[1].fd, SOL_SOCKET, SO_REUSEADDR) != 0);
	omnimodbus_server_close(&station.server);
	(void)close(peer);

	if (loopback_has_ipv6()) {
		open_default("::1");
		CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, entries, ENTRIES), 1);
		CHECK(option_of(entries[0].fd, IPPROTO_IPV6, IPV6_V6ONLY) != 0);
		omnimodbus_server_close(&station.server);
	}
}

static uint64_t time_of_wait(uint64_t limit_us)
{
	uint64_t start = now_us();

	station.tcp.transport.ops->wait(&station.tcp, start + limit_us);
	return now_us() - start;
}

/* On the transport itself. */
static void a_wait_ends_with_a_wanted_event_or_the_time(void)
{
	const struct omnimodbus_transport_ops *ops;
	struct omnimodbus_address address;
	struct omnimodbus_received received;
	uint8_t bytes[4];
	int peers[2];

	CHECK_INT(omnimodbus_tcp_server(&station.tcp, "127.0.0.1", 0, station.entries, ENTRIES),
		  OMNIMODBUS_OK);
	ops = station.tcp.transport.ops;
	if (ops == NULL) {
		return;
	}
	CHECK_INT(ops->open(&station.tcp), OMNIMODBUS_OK);
	CHECK_INT(ops->accept(&station.tcp, &address), OMNIMODBUS_PENDING);
	ops->want(&station.tcp, OMNIMODBUS_LISTENER, OMNIMODBUS_WANT_RECEIVE);
	CHECK(time_of_wait(30U * MS) >= 30U * MS);
	CHECK(time_of_wait(500U) >= 500U); /* less than one millisecond of poll() */
	for (unsigned int i = 0U; i < 2U; i++) {
		peers[i] = connect_here();
		CHECK(time_of_wait(5000U * MS) < 4000U * MS);
		CHECK_INT(ops->accept(&station.tcp, &address), OMNIMODBUS_OK);
		ops->assign(&station.tcp, i);
	}
	/* Nothing is wanted: a new client, bytes and the end of a connection end no wait. */
	ops->want(&station.tcp, OMNIMODBUS_LISTENER, 0U);
	(void)close(connect_here());
	loopback_require(send(peers[1], "abc", 3, 0) == 3, "send");
	(void)close(peers[0]);
	CHECK(time_of_wait(30U * MS) >= 30U * MS);
	/* The sockets are still there. */
	ops->want(&station.tcp, 1, OMNIMODBUS_WANT_RECEIVE);
	CHECK(time_of_wait(5000U * MS) < 4000U * MS);
	CHECK_INT(ops->receive(&station.tcp, 1, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	CHECK_INT(received.count, 3);
	CHECK_BYTES(bytes, "abc", 3);
	CHECK(time_of_wait(30U * MS) >= 30U * MS);
	CHECK_INT(ops->receive(&station.tcp, 0, bytes, sizeof(bytes), &received),
		  OMNIMODBUS_ERROR_CLOSED);
	ops->want(&station.tcp, 1, OMNIMODBUS_WANT_SEND);
	CHECK(time_of_wait(5000U * MS) < 4000U * MS);
	ops->close(&station.tcp, 0);
	ops->close(&station.tcp, 0);
	ops->close(&station.tcp, 1);
	ops->close(&station.tcp, OMNIMODBUS_LISTENER);
	CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0), 0);
	(void)close(peers[1]);
}

static bool a_reply_is_blocked(void)
{
	omnimodbus_pollfd entries[ENTRIES];
	size_t count = omnimodbus_tcp_poll_entries(&station.tcp, entries, ENTRIES);

	for (size_t i = 0U; i < count; i++) {
		if (entries[i].events == POLLOUT) {
			return true;
		}
	}
	return false;
}

/* SEC-2. The buffers are small, so that the replies to all requests are more than twice what the
 * systems were seen to take. Without that, a system may take every reply, and no reply is late. */
static void a_client_that_never_reads_is_closed_and_the_others_go_on(void)
{
	enum { REQUESTS = 4000, REPLY_LIMIT_MS = 1000, MARGIN_MS = 2000 };
	static const uint8_t big[] = {0, 1, 0, 0, 0, 6, 1, 0x03, 0, 0, 0, 125};
	static uint8_t requests[REQUESTS * sizeof(big)];
	const int send_buffer = 65536;
	const uint64_t start = now_us();
	uint64_t free_us = start; /* when no reply was blocked, for the last time */
	uint64_t took_us;
	omnimodbus_pollfd entries[ENTRIES];
	size_t sent = 0U;
	bool good_was_served = false;
	int greedy;
	int good;

	for (size_t i = 0U; i < REQUESTS; i++) {
		memcpy(&requests[i * sizeof(big)], big, sizeof(big));
	}
	CHECK_INT(open_station(&station, 1U, "127.0.0.1", 0U,
			       (struct omnimodbus_server_settings){.send_ms = REPLY_LIMIT_MS}),
		  OMNIMODBUS_OK);
	greedy = connect_to(omnimodbus_tcp_port(&station.tcp), 16384);
	loopback_require(fcntl(greedy, F_SETFL, O_NONBLOCK) == 0, "O_NONBLOCK");
	settle();
	CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, entries, ENTRIES), 2);
	loopback_require(setsockopt(entries[0].fd, SOL_SOCKET, SO_SNDBUF, &send_buffer,
				    sizeof(send_buffer)) == 0,
			 "SO_SNDBUF");
	good = connect_here();
	check_exchange(good);

	while (omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0) > 2U &&
	       now_us() - start < 20000U * MS) {
		if (sent < sizeof(requests)) {
			ssize_t count = send(greedy, &requests[sent], sizeof(requests) - sent,
					     MSG_NOSIGNAL);

			sent += count > 0 ? (size_t)count : 0U;
		}
		if (!a_reply_is_blocked()) {
			free_us = now_us();
		} else if (!good_was_served && now_us() - free_us > REPLY_LIMIT_MS * MS / 2U) {
			check_exchange(good);
			CHECK(a_reply_is_blocked());
			good_was_served = true;
		}
		CHECK_INT(omnimodbus_server_run(&station.server, 100), OMNIMODBUS_OK);
	}
	took_us = now_us() - free_us;
	CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0), 2);
	CHECK(good_was_served);
	CHECK(took_us >= REPLY_LIMIT_MS * MS);
	CHECK(took_us < (REPLY_LIMIT_MS + MARGIN_MS) * MS);
	check_exchange(good);
	omnimodbus_server_close(&station.server);
	(void)close(greedy);
	(void)close(good);
}

static void a_client_that_gave_up_costs_nothing(void)
{
	const struct linger reset = {.l_onoff = 1, .l_linger = 0};
	int peer;

	open_default("127.0.0.1");
	for (unsigned int i = 0U; i < 5U; i++) {
		/* Before the server takes it, and after a request. */
		peer = connect_here();
		(void)setsockopt(peer, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset));
		(void)close(peer);
		peer = connect_here();
		(void)setsockopt(peer, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset));
		(void)send(peer, request, sizeof(request), 0);
		(void)close(peer);
		settle();
		CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0), 1);
	}
	peer = connect_here();
	check_exchange(peer);
	omnimodbus_server_close(&station.server);
	(void)close(peer);
}

/* SEC-3 */
static void a_client_without_a_place_is_closed(void)
{
	int peers[CONNECTIONS];
	int late;

	open_default("127.0.0.1");
	for (unsigned int i = 0U; i < CONNECTIONS; i++) {
		peers[i] = connect_here();
		check_exchange(peers[i]);
	}
	late = connect_here();
	settle();
	CHECK(is_closed(late));
	for (unsigned int i = 0U; i < CONNECTIONS; i++) {
		check_exchange(peers[i]);
	}
	omnimodbus_server_close(&station.server);
	(void)close(late);
	for (unsigned int i = 0U; i < CONNECTIONS; i++) {
		(void)close(peers[i]);
	}
}

static int lowest_free_descriptor(void)
{
	int descriptor = dup(0);

	(void)close(descriptor);
	return descriptor;
}

static void without_a_descriptor_the_clients_go_on_and_new_ones_come_later(void)
{
	struct rlimit limit;
	struct rlimit low;
	unsigned int waits = 0U;
	uint64_t start;
	int peers[3];

	loopback_require(getrlimit(RLIMIT_NOFILE, &limit) == 0, "getrlimit");
	low = limit;
	open_default("127.0.0.1");
	peers[0] = connect_here();
	check_exchange(peers[0]);
	peers[1] = connect_here();
	low.rlim_cur = (rlim_t)lowest_free_descriptor();
	loopback_require(setrlimit(RLIMIT_NOFILE, &low) == 0, "setrlimit");
	/* The client that waits does not end each wait of the server: it looks again after 100 ms and
	 * then after 200 ms. */
	for (start = now_us(); now_us() - start < 300U * MS; waits++) {
		CHECK_INT(omnimodbus_server_run(&station.server, 1000), OMNIMODBUS_OK);
	}
	CHECK(waits <= 5U);
	check_exchange(peers[0]);
	loopback_require(setrlimit(RLIMIT_NOFILE, &limit) == 0, "setrlimit");

	/* A new client gets its place after the pause. Linux has also kept the one that waited;
	 * other systems may have dropped it. */
	peers[2] = connect_here();
	start = now_us();
	while (omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0) < 3U &&
	       now_us() - start < 5000U * MS) {
		CHECK_INT(omnimodbus_server_run(&station.server, 1000), OMNIMODBUS_OK);
	}
	check_exchange(peers[2]);
	check_exchange(peers[0]);
#ifdef __linux__
	check_exchange(peers[1]);
#endif
	omnimodbus_server_close(&station.server);
	for (unsigned int i = 0U; i < 3U; i++) {
		(void)close(peers[i]);
	}
}

/* Of the test program. It never has more than a few. */
static unsigned int open_descriptors(void)
{
	unsigned int count = 0U;

	for (int i = 0; i < 1024; i++) {
		count += fcntl(i, F_GETFD) != -1 ? 1U : 0U;
	}
	return count;
}

/* poll() would fail at once in every wait. */
static void more_entries_than_poll_takes_are_an_error(void)
{
	static omnimodbus_pollfd many[300];
	struct omnimodbus_server_settings settings = {.callbacks = &omnimodbus_table_callbacks,
						      .context = &station.tables,
						      .connections = station.connections,
						      .connection_count = CONNECTIONS};
	struct rlimit limit;
	struct rlimit low;
	unsigned int before = open_descriptors();

	loopback_require(getrlimit(RLIMIT_NOFILE, &limit) == 0, "getrlimit");
	low = limit;
	low.rlim_cur = 200;
	loopback_require(setrlimit(RLIMIT_NOFILE, &low) == 0, "setrlimit");
	CHECK_INT(omnimodbus_tcp_server(&station.tcp, "127.0.0.1", 0, many, 300), OMNIMODBUS_OK);
	station.server = (struct omnimodbus_server){0};
	CHECK_INT(omnimodbus_server_open(&station.server, &station.tcp.transport, &settings),
		  OMNIMODBUS_ERROR_SYSTEM);
	CHECK_INT(station.tcp.transport.system_error, EINVAL);
	omnimodbus_server_close(&station.server);
	loopback_require(setrlimit(RLIMIT_NOFILE, &limit) == 0, "setrlimit");
	CHECK_INT(open_descriptors(), before);
}

static void no_socket_is_left_open(void)
{
	unsigned int before = open_descriptors();

	for (unsigned int i = 0U; i < 5U; i++) {
		int peers[CONNECTIONS + 1U];

		open_default("127.0.0.1");
		for (unsigned int j = 0U; j <= CONNECTIONS; j++) {
			peers[j] = connect_here();
			settle();
		}
		omnimodbus_server_close(&station.server);
		for (unsigned int j = 0U; j <= CONNECTIONS; j++) {
			(void)close(peers[j]);
		}
		(void)open_station(&station, 1U, "127.0.0.1", omnimodbus_tcp_port(&station.tcp),
				   (struct omnimodbus_server_settings){0});
		omnimodbus_server_close(&station.server);
	}
	CHECK_INT(open_descriptors(), before);
}

/* An open server goes on when a program opens it, or its transport, once more. */
static void a_second_open_is_refused_and_the_server_goes_on(void)
{
	struct omnimodbus_server other = {0};
	struct omnimodbus_server_settings settings;
	struct omnimodbus_server_connection others[1];
	unsigned int before = open_descriptors();
	unsigned int while_open;
	uint16_t port;
	int peer;

	open_default("127.0.0.1");
	port = omnimodbus_tcp_port(&station.tcp);
	peer = connect_here();
	check_exchange(peer);
	while_open = open_descriptors();
	settings = station.server.settings;

	CHECK_INT(omnimodbus_server_open(&station.server, &station.tcp.transport, &settings),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_server_open(&other, &station.tcp.transport, &settings),
		  OMNIMODBUS_ERROR_ARGUMENT);
	settings.connections = others;
	settings.connection_count = 1U;
	CHECK_INT(omnimodbus_server_open(&other, &station.tcp.transport, &settings),
		  OMNIMODBUS_ERROR_ARGUMENT);
	CHECK_INT(omnimodbus_server_step(&other), OMNIMODBUS_ERROR_ARGUMENT);
	omnimodbus_server_close(&other);

	CHECK_INT(open_descriptors(), while_open);
	CHECK_INT(omnimodbus_tcp_port(&station.tcp), port);
	CHECK_INT(omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0), 2);
	if (omnimodbus_tcp_poll_entries(&station.tcp, NULL, 0) == 2U &&
	    station.server.transport != NULL) {
		check_exchange(peer);
	}
	omnimodbus_server_close(&station.server);
	(void)close(peer);
	CHECK_INT(open_descriptors(), before);
}

#define PAIRS 4U
#define TURNS 25U

/* QUA-3 and API-4: 4 clients and 4 servers in one thread, with one call of poll(). */
static void one_thread_runs_four_clients_and_four_servers(void)
{
	static struct station stations[PAIRS];
	static struct {
		struct omnimodbus_tcp tcp;
		struct omnimodbus_client client;
		uint16_t value;
		unsigned int done;
	} masters[PAIRS];
	const int failures_before = check_failures;
	unsigned int finished = 0U;

	for (unsigned int i = 0U; i < PAIRS; i++) {
		CHECK_INT(open_station(&stations[i], i + 1U, "127.0.0.1", 0U,
				       (struct omnimodbus_server_settings){0}),
			  OMNIMODBUS_OK);
	}
	for (unsigned int i = 0U; i < PAIRS; i++) {
		CHECK_INT(omnimodbus_tcp_client(&masters[i].tcp, "127.0.0.1",
						omnimodbus_tcp_port(&stations[i].tcp)),
			  OMNIMODBUS_OK);
		CHECK_INT(omnimodbus_client_open(&masters[i].client, &masters[i].tcp.transport,
						 NULL),
			  OMNIMODBUS_OK);
		masters[i].done = 0U;
	}
	while (check_failures == failures_before) {
		omnimodbus_pollfd entries[PAIRS * (ENTRIES + 1U)];
		const size_t size = sizeof(entries) / sizeof(entries[0]);
		uint64_t deadline = OMNIMODBUS_NEVER;
		uint64_t now;
		size_t count = 0U;
		int timeout;

		finished = 0U;
		for (unsigned int i = 0U; i < PAIRS; i++) {
			const struct omnimodbus_request read = {
				.unit = 1,
				.function = OMNIMODBUS_READ_HOLDING_REGISTERS,
				.address = (uint16_t)masters[i].done,
				.quantity = 1,
				.registers = &masters[i].value};
			enum omnimodbus_result result;

			if (masters[i].done == TURNS) {
				finished++;
			} else {
				(void)omnimodbus_client_start(&masters[i].client, &read);
				result = omnimodbus_client_step(&masters[i].client);
				CHECK(result == OMNIMODBUS_OK || result == OMNIMODBUS_PENDING);
				if (result == OMNIMODBUS_OK) {
					CHECK_INT(masters[i].value,
						  1000U * (i + 1U) + masters[i].done);
					masters[i].done++;
					deadline = 0U; /* the next one at once */
				}
			}
			CHECK_INT(omnimodbus_server_step(&stations[i].server), OMNIMODBUS_OK);
		}
		for (unsigned int i = 0U; i < PAIRS; i++) {
			uint64_t client = omnimodbus_client_deadline(&masters[i].client);
			uint64_t server = omnimodbus_server_deadline(&stations[i].server);

			deadline = client < deadline ? client : deadline;
			deadline = server < deadline ? server : deadline;
			count += omnimodbus_tcp_poll_entries(&masters[i].tcp, &entries[count],
							     size - count);
			count += omnimodbus_tcp_poll_entries(&stations[i].tcp, &entries[count],
							     size - count);
		}
		if (finished == PAIRS) {
			break;
		}
		now = now_us();
		timeout = deadline <= now ? 0 : (int)((deadline - now) / 1000U + 1U);
		loopback_require(poll(entries, (nfds_t)count,
				      deadline == OMNIMODBUS_NEVER ? LOOPBACK_LIMIT_MS : timeout) >=
					 0,
				 "poll");
	}
	CHECK_INT(finished, PAIRS);
	for (unsigned int i = 0U; i < PAIRS; i++) {
		omnimodbus_client_close(&masters[i].client);
		omnimodbus_server_close(&stations[i].server);
	}
}

int main(void)
{
	RUN(wrong_arguments_are_refused);
	RUN(serves_ipv4_and_ipv6_and_knows_the_client);
	RUN(a_port_that_is_in_use_is_an_error);
	RUN(the_server_starts_again_on_the_same_port);
	RUN(the_sockets_have_their_options);
	RUN(a_wait_ends_with_a_wanted_event_or_the_time);
	RUN(a_client_that_never_reads_is_closed_and_the_others_go_on);
	RUN(a_client_that_gave_up_costs_nothing);
	RUN(a_client_without_a_place_is_closed);
	RUN(without_a_descriptor_the_clients_go_on_and_new_ones_come_later);
	RUN(more_entries_than_poll_takes_are_an_error);
	RUN(no_socket_is_left_open);
	RUN(a_second_open_is_refused_and_the_server_goes_on);
	RUN(one_thread_runs_four_clients_and_four_servers);
	return check_result();
}
