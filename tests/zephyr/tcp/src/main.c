/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The TCP transport on the sockets of Zephyr's own network stack, over its loopback interface.
 */
#include "station.h"
#include <zephyr/net/loopback.h>
#include <zephyr/net/net_pkt.h>

struct omnimodbus_tcp server_tcp;
struct omnimodbus_server server;
struct omnimodbus_tcp client_tcp;
struct omnimodbus_client client;

static omnimodbus_pollfd server_entries[ENTRIES];
static struct omnimodbus_server_connection connections[CONNECTIONS];
static uint16_t registers[200];
static struct omnimodbus_tables tables = {
	.holding_registers = {registers, 0U, ARRAY_SIZE(registers)}};

uint64_t now_us(void)
{
	return (uint64_t)k_ticks_to_us_floor64(k_uptime_ticks());
}

static struct omnimodbus_address seen;

static bool look_at_client(void *context, const struct omnimodbus_address *peer)
{
	ARG_UNUSED(context);
	seen = *peer;
	return true;
}

static struct omnimodbus_server_settings settings(void)
{
	return (struct omnimodbus_server_settings){
		.callbacks = &omnimodbus_table_callbacks,
		.context = &tables,
		.connections = connections,
		.connection_count = CONNECTIONS,
		.accept = look_at_client,
	};
}

void open_server(const char *address, uint16_t port)
{
	const struct omnimodbus_server_settings all = settings();

	for (size_t i = 0U; i < ARRAY_SIZE(registers); i++) {
		registers[i] = (uint16_t)(1000U + i);
	}
	zassert_equal(omnimodbus_tcp_server(&server_tcp, address, port, server_entries, ENTRIES),
		      OMNIMODBUS_OK);
	zassert_equal(omnimodbus_server_open(&server, &server_tcp.transport, &all), OMNIMODBUS_OK,
		      "errno %d", server_tcp.transport.system_error);
	zassert_not_equal(omnimodbus_tcp_port(&server_tcp), 0U);
}

void settle(void)
{
	const uint64_t end = now_us() + 100U * MS;

	while (now_us() < end) {
		zassert_equal(omnimodbus_server_run(&server, 20U), OMNIMODBUS_OK);
	}
}

enum omnimodbus_result ask(uint16_t address, uint16_t *value)
{
	const struct omnimodbus_request read = {.unit = OMNIMODBUS_UNIT_TCP,
						.function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						.address = address,
						.quantity = 1U,
						.registers = value};
	enum omnimodbus_result result = omnimodbus_client_start(&client, &read);

	if (result != OMNIMODBUS_OK) {
		return result;
	}
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		zassert_equal(omnimodbus_server_run(&server, 1U), OMNIMODBUS_OK);
	}
	return result;
}

static void close_all(void *fixture)
{
	ARG_UNUSED(fixture);
	(void)loopback_set_packet_drop_ratio(0.0f);
	omnimodbus_client_close(&client);
	omnimodbus_server_close(&server);
	/* The stack ends the closed connections. */
	k_msleep(300);
}

ZTEST_SUITE(tcp, NULL, NULL, NULL, close_all, NULL);

static void open_client(const char *host, uint16_t port)
{
	zassert_equal(omnimodbus_tcp_client(&client_tcp, host, port), OMNIMODBUS_OK);
	zassert_equal(omnimodbus_client_open(&client, &client_tcp.transport, NULL), OMNIMODBUS_OK);
}

/* Plain sockets */

static struct net_sockaddr_in loopback_address(uint16_t port)
{
	return (struct net_sockaddr_in){.sin_family = NET_AF_INET,
					.sin_port = net_htons(port),
					.sin_addr = NET_INADDR_LOOPBACK_INIT};
}

int connect_here(void)
{
	const struct net_sockaddr_in address = loopback_address(omnimodbus_tcp_port(&server_tcp));
	int peer = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);

	zassert_true(peer >= 0, "errno %d", errno);
	zassert_ok(zsock_connect(peer, (const struct net_sockaddr *)&address, sizeof(address)),
		   "errno %d", errno);
	return peer;
}

static bool wait_readable(int peer, int timeout_ms)
{
	struct zsock_pollfd entry = {.fd = peer, .events = ZSOCK_POLLIN};

	return zsock_poll(&entry, 1, timeout_ms) == 1;
}

static const uint8_t request[] = {0x0A, 0x0B, 0, 0, 0, 6, 1, 0x03, 0, 5, 0, 1};
static const uint8_t reply[] = {0x0A, 0x0B, 0, 0, 0, 5, 1, 0x03, 2, 0x03, 0xED}; /* 1005 */

void check_exchange(int peer)
{
	uint8_t received[sizeof(reply)] = {0};
	size_t length = 0U;
	const uint64_t end = now_us() + 1000U * MS;

	zassert_equal(zsock_send(peer, request, sizeof(request), 0), sizeof(request));
	while (!wait_readable(peer, 0) && now_us() < end) {
		zassert_equal(omnimodbus_server_run(&server, 20U), OMNIMODBUS_OK);
	}
	while (length < sizeof(received)) {
		ssize_t count;

		zassert_true(wait_readable(peer, 1000));
		count = zsock_recv(peer, &received[length], sizeof(received) - length, 0);
		zassert_true(count > 0, "errno %d", errno);
		length += (size_t)count;
	}
	zassert_mem_equal(received, reply, sizeof(reply));
}

bool is_closed(int peer)
{
	uint8_t byte;

	return wait_readable(peer, 1000) && zsock_recv(peer, &byte, 1, 0) <= 0;
}

/* Listens on 127.0.0.1; *port is then the port that the stack chose. */
static int listen_here(uint16_t *port)
{
	struct net_sockaddr_in address = loopback_address(0U);
	net_socklen_t length = sizeof(address);
	int listener = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);

	zassert_true(listener >= 0, "errno %d", errno);
	zassert_ok(zsock_bind(listener, (struct net_sockaddr *)&address, sizeof(address)));
	zassert_ok(zsock_listen(listener, 1));
	zassert_ok(zsock_getsockname(listener, (struct net_sockaddr *)&address, &length));
	*port = net_ntohs(address.sin_port);
	return listener;
}

/* Opens the transport of the client itself and returns the socket of the other end. */
static int open_transport(int receive_buffer)
{
	const struct omnimodbus_transport_ops *ops;
	uint16_t port;
	int listener = listen_here(&port);
	int peer;
	enum omnimodbus_result result;

	if (receive_buffer != 0) {
		zassert_ok(zsock_setsockopt(listener, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVBUF,
					    &receive_buffer, sizeof(receive_buffer)));
	}
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "127.0.0.1", port), OMNIMODBUS_OK);
	ops = client_tcp.transport.ops;
	ops->want(&client_tcp, 0U, OMNIMODBUS_WANT_RECEIVE);
	while ((result = ops->open(&client_tcp)) == OMNIMODBUS_PENDING) {
		ops->wait(&client_tcp, now_us() + 1000U * MS);
	}
	zassert_equal(result, OMNIMODBUS_OK);
	zassert_true(wait_readable(listener, 1000));
	peer = zsock_accept(listener, NULL, NULL);
	zassert_true(peer >= 0, "errno %d", errno);
	(void)zsock_close(listener);
	return peer;
}

/* The arguments */

/* SEC-5: no short form of an address stands for all addresses. */
ZTEST(tcp, test_wrong_arguments_are_refused)
{
	static const char *const bad[] = {NULL,        "",      "0",          "127.1",
					  "localhost", "1.2.3", "127.0.0.1 ", "300.0.0.1",
					  "*",         ":::",   "%",          "127.0.0.1:502",
					  "[::1]",     "::1%",  "::1%l",      "::1%lo2",
					  "::1%0",     "::1%9", "::1%1x",     "127.0.0.1%lo"};
	const struct omnimodbus_server_settings all = settings();

	for (size_t i = 0U; i < ARRAY_SIZE(bad); i++) {
		zassert_equal(omnimodbus_tcp_server(&server_tcp, bad[i], 0U, server_entries, ENTRIES),
			      OMNIMODBUS_ERROR_ARGUMENT, "address %zu", i);
		zassert_equal(omnimodbus_server_open(&server, &server_tcp.transport, &all),
			      OMNIMODBUS_ERROR_ARGUMENT);
		zassert_equal(omnimodbus_tcp_port(&server_tcp), 0U);
	}
	zassert_equal(omnimodbus_tcp_server(&server_tcp, "127.0.0.1", 0U, server_entries, 1U),
		      OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(omnimodbus_tcp_client(&client_tcp, NULL, 1U), OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "", 1U), OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "127.0.0.1", 0U),
		      OMNIMODBUS_ERROR_ARGUMENT);
	/* No host name has these characters. A port here must not be ignored. */
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "127.0.0.1:502", 1U),
		      OMNIMODBUS_ERROR_HOST);
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "[::1]:502", 1U), OMNIMODBUS_ERROR_HOST);
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "fe80::1%lo2", 1U), OMNIMODBUS_ERROR_HOST);
}

/* The two together */

static void check_client_and_server(const char *address, const char *host)
{
	uint16_t value = 0U;

	open_server(address, 0U);
	open_client(host, omnimodbus_tcp_port(&server_tcp));
	zassert_equal(ask(20U, &value), OMNIMODBUS_OK);
	zassert_equal(value, 1020U);
	zassert_equal(ask(199U, &value), OMNIMODBUS_OK);
	zassert_equal(value, 1199U);
	zassert_equal(ask(200U, &value), OMNIMODBUS_ILLEGAL_DATA_ADDRESS);
	zassert_not_equal(seen.port, 0U);
}

/* TCP-1, SEC-4 */
ZTEST(tcp, test_ipv4)
{
	static const uint8_t expected[16] = {127, 0, 0, 1};

	check_client_and_server("127.0.0.1", "127.0.0.1");
	zassert_equal(seen.family, 4U);
	zassert_equal(seen.scope, 0U);
	zassert_mem_equal(seen.bytes, expected, sizeof(expected));
}

ZTEST(tcp, test_ipv6)
{
	static const uint8_t expected[16] = {[15] = 1};

	if (IS_ENABLED(CONFIG_NET_IPV6)) {
		check_client_and_server("::1", "::1");
		zassert_equal(seen.family, 6U);
		zassert_mem_equal(seen.bytes, expected, sizeof(expected));
		return;
	}
	/* The library knows the address, the stack does not. */
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "::1", 502U), OMNIMODBUS_OK);
	zassert_equal(omnimodbus_client_open(&client, &client_tcp.transport, NULL),
		      OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(client_tcp.transport.system_error, EPFNOSUPPORT, "errno %d",
		      client_tcp.transport.system_error);
}

/* A link-local address needs its interface. The loopback interface of this test is "lo" and 1. */
ZTEST(tcp, test_an_address_with_its_interface)
{
	Z_TEST_SKIP_IFNDEF(CONFIG_NET_IPV6);
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "fe80::1%1", 1U), OMNIMODBUS_OK);
	zassert_equal(client_tcp.addresses[0].scope, 1U);
	zassert_equal(client_tcp.addresses[0].bytes[0], 0xFEU);
	zassert_equal(client_tcp.addresses[0].bytes[15], 1U);
	check_client_and_server("::1%lo", "::1%lo");
	zassert_equal(client_tcp.addresses[0].scope, 1U);
}

ZTEST(tcp, test_all_addresses)
{
	check_client_and_server("0.0.0.0", "127.0.0.1");
}

ZTEST(tcp, test_the_name_of_this_device)
{
	if (IS_ENABLED(CONFIG_DNS_RESOLVER)) {
		check_client_and_server("127.0.0.1", "localhost");
	} else {
		zassert_equal(omnimodbus_tcp_client(&client_tcp, "localhost", 1U),
			      OMNIMODBUS_ERROR_HOST);
	}
}

/* API-4: the application waits for both with one call. */
ZTEST(tcp, test_an_own_event_loop)
{
	uint16_t value = 0U;
	const struct omnimodbus_request read = {.unit = OMNIMODBUS_UNIT_TCP,
						.function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						.address = 7U,
						.quantity = 1U,
						.registers = &value};
	unsigned int turns = 0U;
	enum omnimodbus_result result;

	open_server("127.0.0.1", 0U);
	open_client("127.0.0.1", omnimodbus_tcp_port(&server_tcp));
	zassert_equal(omnimodbus_client_start(&client, &read), OMNIMODBUS_OK);
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		omnimodbus_pollfd entries[ENTRIES + 1U];
		size_t count;

		zassert_equal(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		count = omnimodbus_tcp_poll_entries(&server_tcp, entries, ENTRIES);
		count += omnimodbus_tcp_poll_entries(&client_tcp, &entries[count], 1U);
		zassert_true(zsock_poll(entries, (int)count, 1000) > 0, "errno %d", errno);
		zassert_true(++turns < 100U);
	}
	zassert_equal(result, OMNIMODBUS_OK);
	zassert_equal(value, 1007U);
	/* Without a request, the client has nothing to wait for. */
	zassert_equal(omnimodbus_tcp_poll_entries(&client_tcp, NULL, 0U), 0U);
}

/* The client alone */

ZTEST(tcp, test_a_refused_connection_ends_at_once_and_tells_the_reason)
{
	uint16_t port;
	uint64_t start = now_us();
	enum omnimodbus_result result;

	(void)zsock_close(listen_here(&port));
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "127.0.0.1", port), OMNIMODBUS_OK);
	/* The refusal may come at once or a moment later. */
	result = omnimodbus_client_open(&client, &client_tcp.transport, NULL);
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_read_holding_registers(&client, 1U, 0U, 1U, registers);
	}
	zassert_equal(result, OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(client_tcp.transport.system_error, ECONNREFUSED, "errno %d",
		      client_tcp.transport.system_error);
	zassert_true(now_us() - start < 1000U * MS);
}

/* Shorter than the time that the stack itself tries. */
ZTEST(tcp, test_a_silent_address_ends_in_time)
{
	const struct omnimodbus_client_settings limits = {.connect_ms = 60U};
	uint64_t took;

	zassert_equal(omnimodbus_tcp_client(&client_tcp, "127.0.0.1", 1U), OMNIMODBUS_OK);
	zassert_equal(omnimodbus_client_open(&client, &client_tcp.transport, &limits),
		      OMNIMODBUS_OK);
	zassert_ok(loopback_set_packet_drop_ratio(1.0f));
	took = now_us();
	zassert_equal(omnimodbus_read_holding_registers(&client, 1U, 0U, 1U, registers),
		      OMNIMODBUS_ERROR_TIMEOUT);
	took = now_us() - took;
	zassert_true(took >= 60U * MS && took < 200U * MS, "%u us", (unsigned int)took);
}

static void check_that_it_is_closed(void)
{
	const struct omnimodbus_transport_ops *ops = client_tcp.transport.ops;
	uint8_t bytes[8] = {0};
	struct omnimodbus_received received;
	size_t count;
	enum omnimodbus_result result;

	result = ops->receive(&client_tcp, 0U, bytes, sizeof(bytes), &received);
	zassert_equal(result, OMNIMODBUS_ERROR_CLOSED, "receive: %d, errno %d", result,
		      client_tcp.transport.system_error);
	result = ops->send(&client_tcp, 0U, bytes, sizeof(bytes), &count);
	zassert_equal(result, OMNIMODBUS_ERROR_CLOSED, "send: %d, errno %d", result,
		      client_tcp.transport.system_error);
	zassert_equal(count, 0U);
	ops->close(&client_tcp, 0U);
	ops->close(&client_tcp, 0U);
}

ZTEST(tcp, test_a_closed_connection_is_reported_after_its_last_bytes)
{
	const struct omnimodbus_transport_ops *ops;
	int peer = open_transport(0);
	uint8_t bytes[8] = {0};
	struct omnimodbus_received received;

	ops = client_tcp.transport.ops;
	zassert_equal(zsock_send(peer, "abc", 3, 0), 3);
	(void)zsock_close(peer);
	k_msleep(50);
	zassert_equal(ops->receive(&client_tcp, 0U, bytes, 2U, &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 2U);
	zassert_equal(ops->receive(&client_tcp, 0U, bytes, sizeof(bytes), &received),
		      OMNIMODBUS_OK);
	zassert_equal(received.count, 1U);
	zassert_equal(bytes[0], 'c');
	check_that_it_is_closed();
}

ZTEST(tcp, test_a_reset_connection_is_a_closed_one)
{
	const struct net_linger reset = {.l_onoff = 1, .l_linger = 0};
	int peer = open_transport(0);

	zassert_ok(zsock_setsockopt(peer, ZSOCK_SOL_SOCKET, ZSOCK_SO_LINGER, &reset,
				    sizeof(reset)));
	(void)zsock_close(peer);
	k_msleep(50);
	check_that_it_is_closed();
}

static uint64_t time_of_wait(uint64_t limit_us)
{
	uint64_t start = now_us();

	client_tcp.transport.ops->wait(&client_tcp, start + limit_us);
	return now_us() - start;
}

ZTEST(tcp, test_a_wait_ends_with_the_event_or_the_time)
{
	const struct omnimodbus_transport_ops *ops;
	int peer = open_transport(0);
	uint8_t bytes[4];
	struct omnimodbus_received received = {.count = 99U};

	ops = client_tcp.transport.ops;
	zassert_equal(ops->receive(&client_tcp, 0U, bytes, sizeof(bytes), &received),
		      OMNIMODBUS_OK);
	zassert_equal(received.count, 0U);
	zassert_true(time_of_wait(30U * MS) >= 30U * MS);
	zassert_true(time_of_wait(500U) >= 500U);
	zassert_equal(zsock_send(peer, "x", 1, 0), 1);
	zassert_true(time_of_wait(5000U * MS) < 1000U * MS);
	ops->want(&client_tcp, 0U, OMNIMODBUS_WANT_SEND);
	zassert_true(time_of_wait(5000U * MS) < 1000U * MS);
	/* Nothing is wanted, so not even the end of the connection ends the wait. */
	ops->want(&client_tcp, 0U, 0U);
	(void)zsock_close(peer);
	zassert_true(time_of_wait(30U * MS) >= 30U * MS);
	ops->want(&client_tcp, 0U, OMNIMODBUS_WANT_RECEIVE);
	zassert_equal(ops->receive(&client_tcp, 0U, bytes, 1U, &received), OMNIMODBUS_OK);
	zassert_true(time_of_wait(5000U * MS) < 1000U * MS);
	ops->close(&client_tcp, 0U);
}

/* The peer reads nothing, and then all of it. */
ZTEST(tcp, test_a_full_socket_does_not_wait_and_goes_on_later)
{
	static uint8_t bytes[512];
	const struct omnimodbus_transport_ops *ops;
	int peer = open_transport(1024);
	size_t sent = 0U;
	size_t taken = 0U;
	size_t count = 1U;

	ops = client_tcp.transport.ops;
	ops->want(&client_tcp, 0U, OMNIMODBUS_WANT_SEND);
	while (count > 0U && sent < 100000U) {
		zassert_equal(ops->send(&client_tcp, 0U, bytes, sizeof(bytes), &count),
			      OMNIMODBUS_OK);
		sent += count;
	}
	zassert_equal(count, 0U);
	zassert_true(time_of_wait(30U * MS) >= 30U * MS);
	while (taken < sent) {
		ssize_t got;

		zassert_true(wait_readable(peer, 1000));
		got = zsock_recv(peer, bytes, sizeof(bytes), 0);
		zassert_true(got > 0, "errno %d", errno);
		taken += (size_t)got;
	}
	zassert_true(time_of_wait(5000U * MS) < 1000U * MS);
	zassert_equal(ops->send(&client_tcp, 0U, bytes, 1U, &count), OMNIMODBUS_OK);
	zassert_equal(count, 1U);
	ops->close(&client_tcp, 0U);
	(void)zsock_close(peer);
}

static struct net_buf *taken[CONFIG_NET_BUF_TX_COUNT];

/* Takes all buffers for sending. Returns their number. */
static size_t take_buffers(void)
{
	struct net_buf_pool *pool;
	size_t number = 0U;

	net_pkt_get_info(NULL, NULL, NULL, &pool);
	while (number < ARRAY_SIZE(taken) &&
	       (taken[number] = net_buf_alloc(pool, K_NO_WAIT)) != NULL) {
		number++;
	}
	return number;
}

static void give_buffers(size_t number)
{
	while (number > 0U) {
		net_buf_unref(taken[--number]);
	}
}

/* Other parts of the device can use up the buffers of the stack for a moment. That is no failure of
 * this connection. */
ZTEST(tcp, test_without_a_network_buffer_nothing_is_sent_until_later)
{
	const struct omnimodbus_transport_ops *ops;
	int peer = open_transport(0);
	size_t number = take_buffers();
	size_t count = 99U;
	enum omnimodbus_result result;
	uint64_t took = now_us();
	uint8_t byte;

	ops = client_tcp.transport.ops;
	result = ops->send(&client_tcp, 0U, (const uint8_t *)"x", 1U, &count);
	took = now_us() - took;
	give_buffers(number);
	zassert_equal(result, OMNIMODBUS_OK, "%d, errno %d", result,
		      client_tcp.transport.system_error);
	zassert_equal(count, 0U);
	/* The stack waits for a buffer: CONFIG_NET_TCP_PKT_ALLOC_TIMEOUT, here 10 ms. */
	zassert_true(took < 50U * MS, "%u us", (unsigned int)took);
	zassert_equal(ops->send(&client_tcp, 0U, (const uint8_t *)"x", 1U, &count), OMNIMODBUS_OK);
	zassert_equal(count, 1U);
	zassert_true(wait_readable(peer, 1000));
	zassert_equal(zsock_recv(peer, &byte, 1, 0), 1);
	ops->close(&client_tcp, 0U);
	(void)zsock_close(peer);
}

/* The stack also waits for a buffer when it connects and closes: see tcp.h. The time has a limit. */
ZTEST(tcp, test_connecting_and_closing_without_a_network_buffer_end_soon)
{
	const struct omnimodbus_transport_ops *ops;
	int peer = open_transport(0);
	size_t number = take_buffers();
	enum omnimodbus_result result;
	uint64_t closing = now_us();
	uint64_t connecting;

	ops = client_tcp.transport.ops;
	ops->close(&client_tcp, 0U);
	connecting = now_us();
	closing = connecting - closing;
	ops->want(&client_tcp, 0U, OMNIMODBUS_WANT_RECEIVE);
	result = ops->open(&client_tcp);
	connecting = now_us() - connecting;
	give_buffers(number);
	ops->close(&client_tcp, 0U);
	(void)zsock_close(peer);
	printk("closing %u us, connecting %u us\n", (unsigned int)closing,
	       (unsigned int)connecting);
	zassert_true(closing < 50U * MS, "%u us", (unsigned int)closing);
	zassert_true(connecting < 50U * MS, "%u us", (unsigned int)connecting);
	zassert_equal(result, OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(client_tcp.transport.system_error, ENOBUFS, "errno %d",
		      client_tcp.transport.system_error);
}

/* The server alone */

static int option_of(int descriptor, int level, int name)
{
	int option = 0;
	net_socklen_t length = sizeof(option);

	zassert_ok(zsock_getsockopt(descriptor, level, name, &option, &length), "errno %d", errno);
	return option;
}

/* The connection stays, and the server does not turn without end in the meantime. */
ZTEST(tcp, test_a_server_without_a_network_buffer_replies_later)
{
	uint8_t received[sizeof(reply)];
	unsigned int turns = 0U;
	uint64_t start;
	size_t number;
	int peer;

	open_server("127.0.0.1", 0U);
	peer = connect_here();
	settle();
	zassert_equal(zsock_send(peer, request, sizeof(request), 0), sizeof(request));
	k_msleep(20);
	number = take_buffers();
	start = now_us();
	while (now_us() - start < 200U * MS) {
		zassert_equal(omnimodbus_server_run(&server, 1000U), OMNIMODBUS_OK);
		turns++;
	}
	give_buffers(number);
	zassert_between_inclusive(turns, 2U, 30U, "%u turns", turns);
	zassert_false(wait_readable(peer, 0));
	settle();
	zassert_true(wait_readable(peer, 1000));
	zassert_equal(zsock_recv(peer, received, sizeof(received), 0), sizeof(received));
	zassert_mem_equal(received, reply, sizeof(reply));
	(void)zsock_close(peer);
}

/* Runs the server for 500 ms after its client has sent its last byte. Each turn must wait for an
 * event, so there are only a few. In the end, the connection is closed. */
static void check_that_the_server_rests(void)
{
	const uint64_t end = now_us() + 500U * MS;
	unsigned int turns = 0U;

	while (now_us() < end) {
		zassert_equal(omnimodbus_server_run(&server, 1000U), OMNIMODBUS_OK);
		turns++;
		if (omnimodbus_tcp_poll_entries(&server_tcp, NULL, 0U) == 1U) {
			break;
		}
	}
	printk("%u turns\n", turns);
	zassert_true(turns <= 20U, "%u turns", turns);
	zassert_equal(omnimodbus_tcp_poll_entries(&server_tcp, NULL, 0U), 1U);
}

/* Zephyr reports the end of the peer's bytes at once in each poll call. That must not keep the server
 * busy while it still has a request to answer. */
ZTEST(tcp, test_a_client_that_ends_after_its_request)
{
	int peer;

	open_server("127.0.0.1", 0U);
	peer = connect_here();
	settle();
	zassert_equal(zsock_send(peer, request, sizeof(request), 0), sizeof(request));
	(void)zsock_close(peer);
	k_msleep(20);
	check_that_the_server_rests();
}

/* The server cannot send any more, because its client does not read; then the client ends. */
static void check_a_client_that_ends_without_reading(bool silent)
{
	/* 125 registers, so that a few replies fill the window. */
	static const uint8_t large[] = {0, 1, 0, 0, 0, 6, 1, 0x03, 0, 0, 0, 125};
	const struct net_sockaddr_in address = loopback_address(0U);
	struct net_sockaddr_in to = address;
	omnimodbus_pollfd entries[ENTRIES] = {0};
	int size = 1024;
	int peer;

	open_server("127.0.0.1", 0U);
	to.sin_port = net_htons(omnimodbus_tcp_port(&server_tcp));
	peer = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);
	zassert_true(peer >= 0, "errno %d", errno);
	zassert_ok(zsock_setsockopt(peer, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVBUF, &size, sizeof(size)));
	zassert_ok(zsock_connect(peer, (const struct net_sockaddr *)&to, sizeof(to)));
	for (unsigned int i = 0U; i < 40U && entries[0].events != ZSOCK_POLLOUT; i++) {
		zassert_equal(zsock_send(peer, large, sizeof(large), 0), sizeof(large));
		zassert_equal(omnimodbus_server_run(&server, 20U), OMNIMODBUS_OK);
		zassert_equal(omnimodbus_server_run(&server, 20U), OMNIMODBUS_OK);
		(void)omnimodbus_tcp_poll_entries(&server_tcp, entries, ENTRIES);
	}
	zassert_equal(entries[0].events, ZSOCK_POLLOUT);
	(void)zsock_close(peer);
	if (silent) {
		k_msleep(20);
		zassert_ok(loopback_set_packet_drop_ratio(1.0f));
	}
	check_that_the_server_rests();
}

ZTEST(tcp, test_a_client_that_ends_without_reading)
{
	check_a_client_that_ends_without_reading(false);
}

ZTEST(tcp, test_a_client_that_ends_without_reading_and_is_then_gone)
{
	check_a_client_that_ends_without_reading(true);
}

/* MTG 4.3.2 for the last three. */
ZTEST(tcp, test_the_sockets_have_their_options)
{
	omnimodbus_pollfd entries[ENTRIES];
	int peer;

	open_server("127.0.0.1", 0U);
	peer = connect_here();
	settle();
	zassert_equal(omnimodbus_tcp_poll_entries(&server_tcp, entries, ENTRIES), 2U);
	for (size_t i = 0U; i < 2U; i++) {
		zassert_equal(entries[i].events, ZSOCK_POLLIN);
		zassert_true((zsock_fcntl(entries[i].fd, ZVFS_F_GETFL, 0) & ZVFS_O_NONBLOCK) != 0);
	}
	zassert_not_equal(option_of(entries[0].fd, NET_IPPROTO_TCP, ZSOCK_TCP_NODELAY), 0);
	zassert_not_equal(option_of(entries[0].fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_KEEPALIVE), 0);
	zassert_not_equal(option_of(entries[1].fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_REUSEADDR), 0);
	(void)zsock_close(peer);
}

/* SEC-3. The new client needs a context and a descriptor, although it is refused. */
ZTEST(tcp, test_a_client_without_a_place_is_closed)
{
	int peers[CONNECTIONS];
	int late;

	open_server("127.0.0.1", 0U);
	for (size_t i = 0U; i < CONNECTIONS; i++) {
		peers[i] = connect_here();
		check_exchange(peers[i]);
	}
	late = connect_here();
	settle();
	zassert_true(is_closed(late));
	(void)zsock_close(late);
	for (size_t i = 0U; i < CONNECTIONS; i++) {
		check_exchange(peers[i]);
		(void)zsock_close(peers[i]);
	}
	/* The places are free again. */
	settle();
	zassert_equal(omnimodbus_tcp_poll_entries(&server_tcp, NULL, 0U), 1U);
	late = connect_here();
	check_exchange(late);
	(void)zsock_close(late);
}

ZTEST(tcp, test_a_port_that_is_in_use_is_an_error)
{
	const struct omnimodbus_server_settings all = settings();
	uint16_t port;
	int other = listen_here(&port);

	zassert_equal(omnimodbus_tcp_server(&server_tcp, "127.0.0.1", port, server_entries, ENTRIES),
		      OMNIMODBUS_OK);
	zassert_equal(omnimodbus_server_open(&server, &server_tcp.transport, &all),
		      OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(server_tcp.transport.system_error, EADDRINUSE, "errno %d",
		      server_tcp.transport.system_error);
	zassert_equal(omnimodbus_tcp_port(&server_tcp), 0U);
	(void)zsock_close(other);
}

/* Also shows that no socket is left open: there are more turns than contexts. */
ZTEST(tcp, test_the_server_starts_again_on_the_same_port)
{
	uint16_t port;

	open_server("127.0.0.1", 0U);
	port = omnimodbus_tcp_port(&server_tcp);
	for (unsigned int i = 0U; i < CONFIG_NET_MAX_CONTEXTS + 2U; i++) {
		int peer = connect_here();

		check_exchange(peer);
		omnimodbus_server_close(&server);
		zassert_equal(omnimodbus_tcp_port(&server_tcp), 0U);
		zassert_true(is_closed(peer));
		(void)zsock_close(peer);
		k_msleep(200);
		open_server("127.0.0.1", port);
		zassert_equal(omnimodbus_tcp_port(&server_tcp), port);
	}
}

/* Each wait of the server would fail at once. The stack finds this out only when the clients come. */
ZTEST(tcp, test_more_entries_than_the_poll_call_takes_are_an_error)
{
	static omnimodbus_pollfd many[CONFIG_ZVFS_POLL_MAX + 1];
	const struct omnimodbus_server_settings all = settings();

	zassert_equal(omnimodbus_tcp_server(&server_tcp, "127.0.0.1", 0U, many, ARRAY_SIZE(many)),
		      OMNIMODBUS_OK);
	zassert_equal(omnimodbus_server_open(&server, &server_tcp.transport, &all),
		      OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(server_tcp.transport.system_error, ENOMEM);
	zassert_equal(omnimodbus_tcp_server(&server_tcp, "127.0.0.1", 0U, many,
					    CONFIG_ZVFS_POLL_MAX),
		      OMNIMODBUS_OK);
	zassert_equal(omnimodbus_server_open(&server, &server_tcp.transport, &all), OMNIMODBUS_OK);
}
