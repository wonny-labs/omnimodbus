/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial line in an own event loop with zsock_poll() (API-4).
 */
#include "station.h"
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/fdtable.h>
#include <zephyr/ztest.h>
#include <zephyr/zvfs/eventfd.h>

/* Runs the slave with an own poll call for this time, and returns the number of its steps. */
static unsigned int serve_with_poll(uint32_t ms)
{
	const uint64_t end_us = now_us() + (uint64_t)ms * MS;
	unsigned int steps = 0U;

	while (now_us() < end_us) {
		struct zsock_pollfd entry;
		size_t count;
		uint64_t until_us;
		uint64_t time_us;

		zassert_equal(omb_server_step(&server), OMB_OK);
		steps++;
		zassert_true(steps < 1000U, "the slave always has something to do");
		count = omb_serial_poll_entries(&serial, &entry, 1U);
		until_us = MIN(omb_server_deadline(&server), end_us);
		time_us = now_us();
		zassert_true(zsock_poll(&entry, (int)count,
					until_us > time_us ? (int)((until_us - time_us) / MS + 1U)
							   : 0) >= 0,
			     "errno %d", errno);
	}
	return steps;
}

ZTEST(serial, test_poll_slave)
{
	static const uint8_t reply[] = {3U, 2U, 0x12U, 0x34U};

	registers[7] = 0x1234U;
	open_slave(&line_settings);
	for (unsigned int i = 0U; i < 3U; i++) {
		unsigned int steps;

		put_request(UNIT, 3U, 7U, 1U);
		steps = serve_with_poll(100U);
		zassert_true(steps < 20U, "%u steps", steps);
		check_sent(UNIT, reply, sizeof(reply));
	}
	/* Nothing to do. */
	zassert_true(serve_with_poll(100U) <= 3U);
}

ZTEST(serial, test_poll_entries)
{
	struct zsock_pollfd entry = {.fd = -7};

	zassert_equal(omb_serial_zephyr(&serial, line_uart, &line_settings), OMB_OK);
	zassert_equal(omb_serial_poll_entries(&serial, &entry, 1U), 0U);
	zassert_equal(serial.transport.ops->open(serial.transport.context), OMB_OK);
	zassert_equal(omb_serial_poll_entries(&serial, &entry, 1U), 0U);
	serial.transport.ops->want(serial.transport.context, 0U, OMB_WANT_RECEIVE);
	zassert_equal(omb_serial_poll_entries(&serial, NULL, 0U), 1U);
	zassert_equal(entry.fd, -7);
	zassert_equal(omb_serial_poll_entries(&serial, &entry, 1U), 1U);
	zassert_equal(zsock_poll(&entry, 1, 0), 0);
	serial.transport.ops->close(serial.transport.context, 0U);
	zassert_equal(omb_serial_poll_entries(&serial, &entry, 1U), 0U);
}

/* Bytes that came while nobody wanted them make the entry ready as soon as somebody does. */
ZTEST(serial, test_poll_after_the_bytes)
{
	const struct omb_transport_ops *ops;
	struct omb_received received;
	struct zsock_pollfd entry;
	uint8_t bytes[4];

	zassert_equal(omb_serial_zephyr(&serial, line_uart, &line_settings), OMB_OK);
	ops = serial.transport.ops;
	zassert_equal(ops->open(&serial), OMB_OK);
	put_request(OTHER, 3U, 7U, 1U);
	line_flush();
	k_msleep(20);
	/* The first bytes; reading them ends the event. */
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMB_OK);
	zassert_equal(received.count, sizeof(bytes));
	ops->want(&serial, 0U, OMB_WANT_RECEIVE);
	zassert_equal(omb_serial_poll_entries(&serial, &entry, 1U), 1U);
	zassert_equal(zsock_poll(&entry, 1, 100), 1);
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMB_OK);
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMB_OK);
	zassert_equal(received.count, 0U);
	ops->want(&serial, 0U, OMB_WANT_RECEIVE);
	zassert_equal(zsock_poll(&entry, 1, 20), 0);
	ops->close(&serial, 0U);
}

ZTEST(serial, test_no_event_descriptor_left)
{
	int events[CONFIG_ZVFS_EVENTFD_MAX];
	const struct omb_transport_ops *ops;

	for (size_t i = 0U; i < ARRAY_SIZE(events); i++) {
		events[i] = zvfs_eventfd(0U, 0);
		zassert_true(events[i] >= 0);
	}
	zassert_equal(omb_serial_zephyr(&serial, line_uart, &line_settings), OMB_OK);
	ops = serial.transport.ops;
	zassert_equal(ops->open(&serial), OMB_ERROR_SYSTEM);
	zassert_not_equal(serial.transport.system_error, 0);
	zassert_true(line_is_released());
	for (size_t i = 0U; i < ARRAY_SIZE(events); i++) {
		zassert_ok(zvfs_close(events[i]));
	}
	zassert_equal(ops->open(&serial), OMB_OK);
	ops->close(&serial, 0U);
}
