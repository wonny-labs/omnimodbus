/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * QUA-5: 8 threads without a lock, each with a client and a server on TCP and on a serial line of its
 * own. Every build checks the values. Only one with -DOMNIMODBUS_SANITIZERS=thread also finds data
 * that the threads share by mistake.
 */
#define _XOPEN_SOURCE 700

#include "check.h"
#include "pty.h"
#include <omnimodbus/client.h>
#include <omnimodbus/convert.h>
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/server.h>
#include <omnimodbus/tcp.h>
#include <pthread.h>

#define THREADS     8U
#define UNIT        9U
#define REGISTERS   4U
#define TCP_TURNS   200U
#define LINE_TURNS  10U
#define STEPS_MAX   30000U /* of 1 ms at least, or the exchange has failed */

/* A client and its server. */
struct pair {
	struct omb_client client;
	struct omb_server server;
	struct omb_server_connection connection;
	uint16_t registers[REGISTERS];
	struct omb_tables tables;
};

/* Everything that belongs to one thread. */
struct worker {
	pthread_t thread;
	unsigned int number;
	unsigned int failures; /* check.h counts for one thread only */
	struct pair on_tcp;
	struct omb_tcp tcp_client;
	struct omb_tcp tcp_server;
	omb_pollfd entries[2];
	struct pair on_line;
	struct omb_serial master;
	struct omb_serial slave;
	struct pty master_end;
	struct pty slave_end;
};

static struct worker workers[THREADS];

static void expect(struct worker *worker, bool condition, const char *what)
{
	if (!condition) {
		printf("  thread %u: failed: %s\n", worker->number, what);
		worker->failures++;
	}
}

static void open_server(struct worker *worker, struct pair *pair,
			struct omb_transport *transport)
{
	const struct omb_server_settings settings = {
		.callbacks = &omb_table_callbacks,
		.context = &pair->tables,
		.connections = &pair->connection,
		.connection_count = 1U,
		.unit = UNIT,
	};

	pair->tables = (struct omb_tables){
		.holding_registers = {pair->registers, 0U, REGISTERS}};
	expect(worker, omb_server_open(&pair->server, transport, &settings) == OMB_OK,
	       "open the server");
}

static void open_client(struct worker *worker, struct pair *pair,
			struct omb_transport *transport)
{
	/* Longer than the default, because a sanitizer or an emulator can be slow. */
	const struct omb_client_settings settings = {.reply_ms = 10000U};

	expect(worker, omb_client_open(&pair->client, transport, &settings) == OMB_OK,
	       "open the client");
}

/* Passes on what one end of the serial line has sent, after the time of a real line. */
static void pass(const struct pty *from, const struct pty *to)
{
	struct pollfd entry = {.fd = from->line, .events = POLLIN};
	uint8_t data[64];

	if (poll(&entry, 1, 0) == 1 && (entry.revents & POLLIN) != 0) {
		ssize_t count = read(from->line, data, sizeof(data));

		pty_require(count > 0, "read from the line");
		pty_line_time(from, (size_t)count);
		pty_send(to, data, (size_t)count);
	}
}

/* Writes a number that no other thread has, and reads it in the same request. */
static void exchange(struct worker *worker, struct pair *pair, unsigned int turn)
{
	const uint32_t value = (worker->number << 24) | turn;
	uint16_t written[2];
	uint16_t read[2] = {0};
	const struct omb_request request = {
		.unit = UNIT,
		.function = OMB_WRITE_READ_REGISTERS,
		.address = 1U,
		.quantity = 2U,
		.registers = read,
		.write_address = 1U,
		.write_quantity = 2U,
		.write_registers = written,
	};
	enum omb_result result;

	omb_set_uint32(written, value, OMB_ORDER_ABCD);
	result = omb_client_start(&pair->client, &request);
	expect(worker, result == OMB_OK, "start the request");
	if (result == OMB_OK) {
		result = OMB_PENDING;
	}
	for (unsigned int i = 0U; i < STEPS_MAX && result == OMB_PENDING; i++) {
		result = omb_client_step(&pair->client);
		expect(worker, omb_server_step(&pair->server) == OMB_OK,
		       "step the server");
		if (pair == &worker->on_line) {
			pass(&worker->master_end, &worker->slave_end);
			pass(&worker->slave_end, &worker->master_end);
		}
		if (result == OMB_PENDING) {
			(void)poll(NULL, 0, 1);
		}
	}
	expect(worker, result == OMB_OK, omb_result_text(result));
	expect(worker, omb_get_uint32(read, OMB_ORDER_ABCD) == value,
	       "read the written value");
}

static void *work(void *argument)
{
	const struct omb_serial_settings line = {.baud = 115200,
						 .parity = OMB_PARITY_NONE};
	struct worker *worker = argument;

	expect(worker,
	       omb_tcp_server_init(&worker->tcp_server, "127.0.0.1", 0U, worker->entries, 2U) ==
		       OMB_OK,
	       "prepare the TCP server");
	open_server(worker, &worker->on_tcp, &worker->tcp_server.transport);
	expect(worker,
	       omb_tcp_client_init(&worker->tcp_client, "127.0.0.1",
				   omb_tcp_port(&worker->tcp_server)) == OMB_OK,
	       "prepare the TCP client");
	open_client(worker, &worker->on_tcp, &worker->tcp_client.transport);

	expect(worker,
	       omb_serial_linux_init(&worker->slave, worker->slave_end.name, &line) ==
		       OMB_OK,
	       "prepare the slave");
	open_server(worker, &worker->on_line, &worker->slave.transport);
	expect(worker,
	       omb_serial_linux_init(&worker->master, worker->master_end.name, &line) ==
		       OMB_OK,
	       "prepare the master");
	open_client(worker, &worker->on_line, &worker->master.transport);

	for (unsigned int i = 0U; i < TCP_TURNS && worker->failures == 0U; i++) {
		exchange(worker, &worker->on_tcp, i);
	}
	for (unsigned int i = 0U; i < LINE_TURNS && worker->failures == 0U; i++) {
		exchange(worker, &worker->on_line, i);
	}
	omb_client_close(&worker->on_tcp.client);
	omb_server_close(&worker->on_tcp.server);
	omb_client_close(&worker->on_line.client);
	omb_server_close(&worker->on_line.server);
	return NULL;
}

static void eight_threads_use_their_own_clients_and_servers(void)
{
	/* ptsname() of the C library need not be safe in threads. */
	for (unsigned int i = 0U; i < THREADS; i++) {
		workers[i].number = i;
		pty_open(&workers[i].master_end);
		pty_open(&workers[i].slave_end);
	}
	for (unsigned int i = 0U; i < THREADS; i++) {
		pty_require(pthread_create(&workers[i].thread, NULL, work, &workers[i]) == 0,
			    "pthread_create");
	}
	for (unsigned int i = 0U; i < THREADS; i++) {
		(void)pthread_join(workers[i].thread, NULL);
		CHECK_INT(workers[i].failures, 0);
		pty_close(&workers[i].master_end);
		pty_close(&workers[i].slave_end);
	}
}

int main(void)
{
	RUN(eight_threads_use_their_own_clients_and_servers);
	return check_result();
}
