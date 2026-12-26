/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The lookup of host names (TCP-1). A thread of the test is the name server. The first character of a
 * name says what it answers, see serve().
 */
#include "station.h"
#include <zephyr/net/dns_resolve.h>

#define HEADER       12U
#define TYPE_A       1U
#define TYPE_AAAA    28U
#define NO_SUCH_NAME 3U

static unsigned int questions;

/* Appends an address to the reply; returns the new length. */
static size_t add_address(uint8_t *message, size_t length, uint8_t type, const uint8_t *address,
			  size_t size)
{
	/* The name of the question, type, class, 60 s, size of the address. */
	const uint8_t record[] = {0xC0, HEADER, 0, type, 0, 1, 0, 0, 0, 60, 0, (uint8_t)size};

	memcpy(&message[length], record, sizeof(record));
	memcpy(&message[length + sizeof(record)], address, size);
	message[7]++;
	return length + sizeof(record) + size;
}

/* Makes the reply to a question of length bytes in place. Returns its length, or 0 for none. */
static size_t serve(uint8_t *message, size_t length)
{
	static const uint8_t nobody[] = {127, 0, 0, 9};
	static const uint8_t v4[] = {127, 0, 0, 1};
	static const uint8_t v6[16] = {[15] = 1};
	const char kind = (char)message[HEADER + 1U];
	const uint8_t type = message[length - 3U];

	questions++;
	message[2] = 0x81; /* a reply */
	message[3] = 0x80;
	switch (kind) {
	case 'b': /* both families */
		return type == TYPE_A ? add_address(message, length, type, v4, sizeof(v4))
				      : add_address(message, length, type, v6, sizeof(v6));
	case 'm': /* many addresses, the last one is good */
		if (type != TYPE_A) {
			break;
		}
		for (size_t i = 0U; i < OMNIMODBUS_TCP_ADDRESSES - 1U; i++) {
			length = add_address(message, length, type, nobody, sizeof(nobody));
		}
		return add_address(message, length, type, v4, sizeof(v4));
	case '6':
		if (type == TYPE_AAAA) {
			return add_address(message, length, type, v6, sizeof(v6));
		}
		break;
	case 's': /* silent */
		return 0U;
	case 'l': /* the first question is lost */
		if (questions == 1U) {
			return 0U;
		}
		return type == TYPE_A ? add_address(message, length, type, v4, sizeof(v4)) : length;
	default:
		break;
	}
	message[3] |= NO_SUCH_NAME;
	return length;
}

static void run_name_server(void *p1, void *p2, void *p3)
{
	static uint8_t message[512];
	struct net_sockaddr_in address = {.sin_family = NET_AF_INET,
					  .sin_port = net_htons(15353),
					  .sin_addr = NET_INADDR_LOOPBACK_INIT};
	int socket = zsock_socket(NET_AF_INET, NET_SOCK_DGRAM, NET_IPPROTO_UDP);

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	if (socket < 0 ||
	    zsock_bind(socket, (struct net_sockaddr *)&address, sizeof(address)) != 0) {
		printk("no name server: errno %d\n", errno);
		return;
	}
	for (;;) {
		struct net_sockaddr_in from;
		net_socklen_t from_length = sizeof(from);
		ssize_t count = zsock_recvfrom(socket, message, 200U, 0,
					       (struct net_sockaddr *)&from, &from_length);
		size_t length = count > (ssize_t)HEADER ? serve(message, (size_t)count) : 0U;

		if (length > 0U) {
			(void)zsock_sendto(socket, message, length, 0,
					   (struct net_sockaddr *)&from, from_length);
		}
	}
}

K_THREAD_DEFINE(name_server, 2048, run_name_server, NULL, NULL, NULL, 5, 0, 0);

static void check_name(const char *address, const char *host)
{
	uint16_t value = 0U;

	open_server(address, 0U);
	zassert_equal(omnimodbus_tcp_client(&client_tcp, host, omnimodbus_tcp_port(&server_tcp)),
		      OMNIMODBUS_OK);
	zassert_equal(omnimodbus_client_open(&client, &client_tcp.transport, NULL), OMNIMODBUS_OK);
	zassert_equal(ask(3U, &value), OMNIMODBUS_OK);
	zassert_equal(value, 1003U);
}

/* The server listens on one of the two addresses only. */
ZTEST(tcp, test_a_name_with_both_families)
{
	check_name("127.0.0.1", "both4.example");
	zassert_equal(client_tcp.address_count, 2U);
	omnimodbus_client_close(&client);
	omnimodbus_server_close(&server);
	check_name("::1", "both6.example");
}

ZTEST(tcp, test_a_name_with_ipv6_only)
{
	check_name("::1", "6.example");
	zassert_equal(client_tcp.address_count, 1U);
}

ZTEST(tcp, test_a_name_with_several_addresses)
{
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "many.example", 502U), OMNIMODBUS_OK);
	zassert_equal(client_tcp.address_count, OMNIMODBUS_TCP_ADDRESSES);
	zassert_equal(client_tcp.addresses[OMNIMODBUS_TCP_ADDRESSES - 1U].bytes[3], 1U);
	zassert_equal(client_tcp.addresses[OMNIMODBUS_TCP_ADDRESSES - 1U].port, 502U);
}

ZTEST(tcp, test_an_unknown_name)
{
	uint64_t start = now_us();

	zassert_equal(omnimodbus_tcp_client(&client_tcp, "unknown.example", 502U),
		      OMNIMODBUS_ERROR_HOST);
	zassert_true(now_us() - start < 1000U * MS);
	zassert_is_null(client_tcp.transport.ops);
}

/* A datagram can get lost, and the resolver asks only once. */
ZTEST(tcp, test_a_lost_question_is_asked_again)
{
	questions = 0U;
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "lost.example", 502U), OMNIMODBUS_OK);
	zassert_equal(client_tcp.address_count, 1U);
	zassert_equal(client_tcp.addresses[0].family, 4U);
}

static K_SEM_DEFINE(other_lookup, 0, 1);

static void end_other_lookup(enum dns_resolve_status status, struct dns_addrinfo *info, void *data)
{
	ARG_UNUSED(status);
	ARG_UNUSED(data);
	if (info == NULL) {
		k_sem_give(&other_lookup);
	}
}

/* CONFIG_DNS_NUM_CONCUR_QUERIES is 1: another part of the program uses the resolver. */
ZTEST(tcp, test_a_busy_resolver_is_an_error_of_the_system)
{
	zassert_ok(dns_get_addr_info("silent.example", DNS_QUERY_TYPE_A, NULL, end_other_lookup,
				     NULL, 300));
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "6.example", 502U),
		      OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(client_tcp.transport.system_error, EAGAIN, "errno %d",
		      client_tcp.transport.system_error);
	zassert_ok(k_sem_take(&other_lookup, K_SECONDS(2)));
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "6.example", 502U), OMNIMODBUS_OK);
}

/* The only call that waits has a limit, and leaves nothing behind that the resolver would use. */
ZTEST(tcp, test_a_silent_name_server)
{
	uint64_t took = now_us();

	questions = 0U;
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "silent.example", 502U),
		      OMNIMODBUS_ERROR_HOST);
	took = now_us() - took;
	zassert_true(questions > 0U);
	zassert_between_inclusive(took, 4000U * MS, 6000U * MS, "%u ms", (unsigned int)(took / MS));
	zassert_equal(omnimodbus_tcp_client(&client_tcp, "6.example", 502U), OMNIMODBUS_OK);
}
