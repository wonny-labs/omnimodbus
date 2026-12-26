/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The end of a frame when the characters are shorter than a tick, and the driver cannot tell it. The
 * line may be released late, but never before the last stop bit.
 */
#include "line.h"
#include <errno.h>
#include <omnimodbus/serial_zephyr.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#define TICK_US      500U
#define CHARACTER_US 24U /* 460800 baud with parity */
#define FIFO         16U

BUILD_ASSERT(CONFIG_SYS_CLOCK_TICKS_PER_SEC == 1000000U / TICK_US);
BUILD_ASSERT(CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE < 255, "an echo must not fit into the ring");

static struct omnimodbus_serial serial;
static const struct omnimodbus_serial_settings settings = {
	.baud = 460800U,
	.driver_enable = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), driver_enable_gpios),
};
static uint8_t frame[255];

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	line_reset();
	line_driver.fast_character_us = CHARACTER_US;
	line_driver.can_complete = false;
	zassert_equal(omnimodbus_serial_zephyr(&serial, line_uart, &settings), OMNIMODBUS_OK);
	zassert_equal(serial.transport.ops->open(&serial), OMNIMODBUS_OK);
}

static void after(void *fixture)
{
	ARG_UNUSED(fixture);
	serial.transport.ops->close(&serial, 0U);
}

ZTEST_SUITE(ticks, NULL, NULL, before, after, NULL);

/* Sends so long after a tick, and returns how long after the last stop bit the line is released. */
static int32_t send(size_t length, uint32_t after_tick_us)
{
	const int64_t tick = k_uptime_ticks();
	uint32_t start;
	int32_t late;
	size_t count = 0U;

	while (k_uptime_ticks() == tick) {
		k_busy_wait(2U);
	}
	k_busy_wait(after_tick_us);
	zassert_equal(serial.transport.ops->send(&serial, 0U, frame, length, &count),
		      OMNIMODBUS_OK);
	zassert_equal(count, length);
	start = k_cycle_get_32();
	while (gpio_emul_output_get_dt(&settings.driver_enable) == 1) {
		zassert_true(k_cyc_to_us_floor32(k_cycle_get_32() - start) < 50000U);
		k_busy_wait(2U);
	}
	late = (int32_t)(k_cycle_get_32() - line_fast_end());
	k_msleep(5);
	return late < 0 ? -(int32_t)k_cyc_to_us_ceil32((uint32_t)-late)
			: (int32_t)k_cyc_to_us_floor32((uint32_t)late);
}

ZTEST(ticks, test_line_is_not_released_early)
{
	int32_t longest_us = 0;

	for (uint32_t late_us = 0U; late_us < TICK_US; late_us += 90U) {
		for (uint32_t after_us = 0U; after_us < TICK_US; after_us += 45U) {
			for (size_t length = 1U; length <= FIFO; length += 5U) {
				int32_t release_us;

				line_driver.late_us = late_us;
				release_us = send(length, after_us);
				zassert_true(release_us >= 0,
					     "%zu bytes, %u us after a tick, handler %u us late: "
					     "%d us too early",
					     length, after_us, late_us, -release_us);
				longest_us = MAX(longest_us, release_us);
			}
		}
	}
	/* The silence between two frames, so the reply of the other side is not disturbed. */
	zassert_true(longest_us < 1750, "%d us", longest_us);
}

/* The driver calls the handler in a loop, and its FIFO is empty before a timer could refill it. The
 * frame must stay whole. */
ZTEST(ticks, test_driver_calls_the_handler_until_disabled)
{
	line_driver.calls_until_disabled = true;
	for (uint32_t after_us = 0U; after_us < TICK_US; after_us += 45U) {
		const int32_t release_us = send(sizeof(frame), after_us);

		zassert_between_inclusive(release_us, 0, 1750, "%d us", release_us);
		zassert_false(line_fast_gap());
	}
}

/* There, the thread waits for the UART, but not for ever. */
ZTEST(ticks, test_uart_does_not_send_and_the_driver_calls)
{
	const int64_t start_ms = k_uptime_get();
	size_t count;

	line_driver.calls_until_disabled = true;
	line_driver.stuck = true;
	zassert_equal(serial.transport.ops->send(&serial, 0U, frame, sizeof(frame), &count),
		      OMNIMODBUS_OK);
	zassert_true(k_uptime_get() - start_ms < 50);
	zassert_equal(serial.transport.ops->send(&serial, 0U, frame, sizeof(frame), &count),
		      OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(serial.transport.system_error, EIO);
}

static K_THREAD_STACK_DEFINE(other_stack, 1024);
static struct k_thread other_thread;
static volatile unsigned int other_runs;

/* Has a little to do in every tick or two. */
static void run_other(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		k_sleep(K_TICKS(1));
		other_runs++;
	}
}

/* The runs of a more urgent thread while the call sends. */
static unsigned int runs_while_sending(size_t length)
{
	const unsigned int runs = other_runs;
	size_t count = 0U;

	zassert_equal(serial.transport.ops->send(&serial, 0U, frame, length, &count),
		      OMNIMODBUS_OK);
	zassert_equal(count, length);
	return other_runs - runs;
}

/* During the wait for the UART, more urgent threads run, and the echo is received. */
ZTEST(ticks, test_other_threads_run_while_the_driver_calls)
{
	const int priority = k_thread_priority_get(k_current_get());
	const struct omnimodbus_transport_ops *ops = serial.transport.ops;
	struct omnimodbus_received received;
	uint8_t bytes[sizeof(frame)];
	unsigned int runs[2];

	for (size_t i = 0U; i < sizeof(frame); i++) {
		frame[i] = (uint8_t)i;
	}
	(void)k_thread_create(&other_thread, other_stack, K_THREAD_STACK_SIZEOF(other_stack),
			      run_other, NULL, NULL, NULL, K_PRIO_PREEMPT(1), 0, K_NO_WAIT);
	k_thread_priority_set(k_current_get(), K_PRIO_PREEMPT(5));
	line_driver.calls_until_disabled = true;
	/* 6 ms */
	runs[0] = runs_while_sending(sizeof(frame));
	k_msleep(20);
	zassert_true(ops->sent(&serial, 0U));
	zassert_false(line_fast_gap());
	/* 2.4 ms, and as many bytes as fit into the ring */
	line_echo(true);
	runs[1] = runs_while_sending(100U);
	k_msleep(20);
	zassert_true(ops->sent(&serial, 0U));
	zassert_false(line_fast_gap());
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 100U, "%zu bytes", received.count);
	zassert_false(received.damaged);
	zassert_mem_equal(bytes, frame, 100U);
	/* The echo of a longer frame does not fit, because this thread cannot take it in time. */
	(void)runs_while_sending(sizeof(frame));
	k_msleep(20);
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	zassert_equal(received.count, CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE);
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	zassert_true(received.damaged);
	k_thread_abort(&other_thread);
	k_thread_priority_set(k_current_get(), priority);
	zassert_true(runs[0] >= 4U, "%u runs", runs[0]);
	/* The last run can come when the UART already has the whole frame. */
	zassert_true(runs[1] >= 2U, "%u runs with an echo", runs[1]);
}
