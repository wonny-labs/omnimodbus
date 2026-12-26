/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * SRV-4: another thread uses the data of a server and never sees half of a write.
 */
#define _POSIX_C_SOURCE 200809L

#include "check.h"
#include "sim_server.h"
#include <omnimodbus/server.h>
#include <pthread.h>
#include <time.h>

#define REGISTERS OMNIMODBUS_WRITE_REGISTERS_MAX
#define WRITES    20000U

static struct sim_server sim;
static struct omnimodbus_server_connection connection;
static uint16_t registers[REGISTERS];

/* Protects registers and the members. */
static struct shared {
	pthread_mutex_t mutex;
	bool done;
	unsigned int looks;
	unsigned int changes;
	unsigned int halves;
} shared = {.mutex = PTHREAD_MUTEX_INITIALIZER};

static void take_lock(void *context)
{
	(void)context;
	(void)pthread_mutex_lock(&shared.mutex);
}

static void give_lock(void *context)
{
	(void)context;
	(void)pthread_mutex_unlock(&shared.mutex);
}

/* Each write gives all registers the same value. */
static void *look_at_registers(void *unused)
{
	/* Leaves the lock to the server between two looks; a mutex need not be fair. */
	const struct timespec pause = {.tv_nsec = 1000};
	uint16_t last = 0U;
	bool done = false;

	while (!done) {
		(void)pthread_mutex_lock(&shared.mutex);
		for (size_t i = 1U; i < REGISTERS; i++) {
			if (registers[i] != registers[0]) {
				shared.halves++;
				break;
			}
		}
		shared.changes += registers[0] != last ? 1U : 0U;
		last = registers[0];
		shared.looks++;
		done = shared.done;
		(void)pthread_mutex_unlock(&shared.mutex);
		(void)nanosleep(&pause, NULL);
	}
	return unused;
}

static unsigned int looks(void)
{
	unsigned int count;

	take_lock(NULL);
	count = shared.looks;
	give_lock(NULL);
	return count;
}

static void another_thread_never_sees_half_of_a_write(void)
{
	struct omnimodbus_tables tables = {.holding_registers = {registers, 0U, REGISTERS}};
	const struct omnimodbus_server_settings settings = {.callbacks =
								    &omnimodbus_table_callbacks,
							    .context = &tables,
							    .connections = &connection,
							    .connection_count = 1,
							    .begin = take_lock,
							    .end = give_lock};
	struct omnimodbus_server server = {0};
	struct sim_peer *peer = &sim.peers[0];
	pthread_t thread;

	sim_server_init(&sim, 1);
	CHECK_INT(omnimodbus_server_open(&server, &sim.transport, &settings), OMNIMODBUS_OK);
	peer->arrives_us = sim.now_us;
	CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
	if (pthread_create(&thread, NULL, look_at_registers, NULL) != 0) {
		sim_server_fail("no thread");
	}
	/* The first look comes before the first write. */
	while (looks() == 0U) {
	}
	for (unsigned int i = 1U; i <= WRITES; i++) {
		uint8_t request[OMNIMODBUS_TCP_FRAME_MAX];
		uint16_t values[REGISTERS];
		size_t length;

		for (size_t j = 0U; j < REGISTERS; j++) {
			values[j] = (uint16_t)i;
		}
		length = omnimodbus_request_write_registers(&request[OMNIMODBUS_TCP_HEADER_LENGTH],
							    OMNIMODBUS_PDU_MAX,
							    OMNIMODBUS_WRITE_MULTIPLE_REGISTERS, 0U,
							    REGISTERS, values);
		length = omnimodbus_tcp_frame_finish(request, sizeof(request), (uint16_t)i, 1U,
						     length);
		peer->count = 0U;
		peer->taken = 0U;
		peer->received_count = 0U;
		sim_peer_sends(&sim, peer, request, length, 0U, 0U);
		CHECK_INT(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		CHECK_INT(peer->received_count, 12);
	}
	take_lock(NULL);
	shared.done = true;
	give_lock(NULL);
	(void)pthread_join(thread, NULL);
	CHECK_INT(shared.halves, 0);
	CHECK(shared.changes > 1U);
	printf("       (%u looks, %u changes seen)\n", shared.looks, shared.changes);
	omnimodbus_server_close(&server);
}

int main(void)
{
	RUN(another_thread_never_sees_half_of_a_write);
	return check_result();
}
