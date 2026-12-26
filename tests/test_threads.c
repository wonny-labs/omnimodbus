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
	struct omnimodbus_client client;
	struct omnimodbus_server server;
	struct omnimodbus_server_connection connection;
	uint16_t registers[REGISTERS];
	struct omnimodbus_tables tables;
};

/* Everything that belongs to one thread. */
struct worker {
	pthread_t thread;
	unsigned int number;
	unsigned int failures; /* check.h counts for one thread only */
	struct pair on_tcp;
	struct omnimodbus_tcp tcp_client;
	struct omnimodbus_tcp tcp_server;
	struct omnimodbus_tcp_slot slots[2];
	struct pair on_line;
	struct omnimodbus_serial master;
	struct omnimodbus_serial slave;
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
			struct omnimodbus_transport *transport)
{
	const struct omnimodbus_server_settings settings = {
		.callbacks = &omnimodbus_table_callbacks,
		.context = &pair->tables,
		.connections = &pair->connection,
		.connection_count = 1U,
		.unit = UNIT,
	};

	pair->tables = (struct omnimodbus_tables){
		.holding_registers = {pair->registers, 0U, REGISTERS}};
	expect(worker, omnimodbus_server_open(&pair->server, transport, &settings) == OMNIMODBUS_OK,
	       "open the server");
}

static void open_client(struct worker *worker, struct pair *pair,
			struct omnimodbus_transport *transport)
{
	/* Longer than the default, because a sanitizer or an emulator can be slow. */
	const struct omnimodbus_client_settings settings = {.reply_ms = 10000U};

	expect(worker, omnimodbus_client_open(&pair->client, transport, &settings) == OMNIMODBUS_OK,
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
	const struct omnimodbus_request request = {
		.unit = UNIT,
		.function = OMNIMODBUS_READ_WRITE_REGISTERS,
		.address = 1U,
		.quantity = 2U,
		.registers = read,
		.write_address = 1U,
		.write_quantity = 2U,
		.write_registers = written,
	};
	enum omnimodbus_result result;

	omnimodbus_set_uint32(written, value, OMNIMODBUS_ORDER_ABCD);
	result = omnimodbus_client_start(&pair->client, &request);
	expect(worker, result == OMNIMODBUS_OK, "start the request");
	if (result == OMNIMODBUS_OK) {
		result = OMNIMODBUS_PENDING;
	}
	for (unsigned int i = 0U; i < STEPS_MAX && result == OMNIMODBUS_PENDING; i++) {
		result = omnimodbus_client_step(&pair->client);
		expect(worker, omnimodbus_server_step(&pair->server) == OMNIMODBUS_OK,
		       "step the server");
		if (pair == &worker->on_line) {
			pass(&worker->master_end, &worker->slave_end);
			pass(&worker->slave_end, &worker->master_end);
		}
		if (result == OMNIMODBUS_PENDING) {
			(void)poll(NULL, 0, 1);
		}
	}
	expect(worker, result == OMNIMODBUS_OK, omnimodbus_result_text(result));
	expect(worker, omnimodbus_get_uint32(read, OMNIMODBUS_ORDER_ABCD) == value,
	       "read the written value");
}

static void *work(void *argument)
{
	const struct omnimodbus_serial_settings line = {.baud = 115200,
							.parity = OMNIMODBUS_PARITY_NONE};
	struct worker *worker = argument;

	expect(worker,
	       omnimodbus_tcp_server(&worker->tcp_server, "127.0.0.1", 0U, worker->slots, 2U) ==
		       OMNIMODBUS_OK,
	       "prepare the TCP server");
	open_server(worker, &worker->on_tcp, &worker->tcp_server.transport);
	expect(worker,
	       omnimodbus_tcp_client(&worker->tcp_client, "127.0.0.1",
				     omnimodbus_tcp_port(&worker->tcp_server)) == OMNIMODBUS_OK,
	       "prepare the TCP client");
	open_client(worker, &worker->on_tcp, &worker->tcp_client.transport);

	expect(worker,
	       omnimodbus_serial_linux(&worker->slave, worker->slave_end.name, &line) ==
		       OMNIMODBUS_OK,
	       "prepare the slave");
	open_server(worker, &worker->on_line, &worker->slave.transport);
	expect(worker,
	       omnimodbus_serial_linux(&worker->master, worker->master_end.name, &line) ==
		       OMNIMODBUS_OK,
	       "prepare the master");
	open_client(worker, &worker->on_line, &worker->master.transport);

	for (unsigned int i = 0U; i < TCP_TURNS && worker->failures == 0U; i++) {
		exchange(worker, &worker->on_tcp, i);
	}
	for (unsigned int i = 0U; i < LINE_TURNS && worker->failures == 0U; i++) {
		exchange(worker, &worker->on_line, i);
	}
	omnimodbus_client_close(&worker->on_tcp.client);
	omnimodbus_server_close(&worker->on_tcp.server);
	omnimodbus_client_close(&worker->on_line.client);
	omnimodbus_server_close(&worker->on_line.server);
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
