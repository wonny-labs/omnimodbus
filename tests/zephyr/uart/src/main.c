/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A master and a slave on two UARTs of the board, with the driver and the interrupts of the board.
 * QEMU joins the two. It has no baud rate, so the frames are short: the whole request must be able to
 * leave before the slave answers.
 */
#include <errno.h>
#include <omnimodbus.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/ztest.h>

#define UNIT      9U
#define MS        1000U
#define EXCHANGES 20U

/* The devicetree sets this line, because the driver has no uart_configure(). */
static const struct omnimodbus_serial_settings settings = {
	.baud = 115200U, .parity = OMNIMODBUS_PARITY_NONE, .piece_gap_ms = 20U};

static struct omnimodbus_serial slave_serial;
static struct omnimodbus_serial master_serial;
static struct omnimodbus_server slave;
static struct omnimodbus_client master;
static struct omnimodbus_server_connection connection;
static uint16_t values[50];
static struct omnimodbus_tables tables = {.holding_registers = {values, 0U, ARRAY_SIZE(values)}};

static uint64_t now_us(void)
{
	return k_ticks_to_us_floor64((uint64_t)k_uptime_ticks());
}

static struct k_thread slave_thread;
static K_THREAD_STACK_DEFINE(slave_stack, 2048);
static volatile bool stop = true;

static void open_both(void *fixture)
{
	const struct omnimodbus_server_settings all = {.callbacks = &omnimodbus_table_callbacks,
						       .context = &tables,
						       .connections = &connection,
						       .connection_count = 1U,
						       .unit = UNIT};

	ARG_UNUSED(fixture);
	zassert_equal(omnimodbus_serial_zephyr(&slave_serial, DEVICE_DT_GET(DT_NODELABEL(uart1)),
					       &settings),
		      OMNIMODBUS_OK);
	zassert_equal(omnimodbus_serial_zephyr(&master_serial, DEVICE_DT_GET(DT_NODELABEL(uart2)),
					       &settings),
		      OMNIMODBUS_OK);
	zassert_equal(omnimodbus_server_open(&slave, &slave_serial.transport, &all), OMNIMODBUS_OK);
	zassert_equal(omnimodbus_client_open(&master, &master_serial.transport, NULL),
		      OMNIMODBUS_OK);
	/* The slave takes requests after its first pause, and it must look at the line in the pause. */
	for (const uint64_t end_us = now_us() + 60U * MS; now_us() < end_us;) {
		zassert_equal(omnimodbus_server_run(&slave, 10U), OMNIMODBUS_OK);
	}
	for (size_t i = 0U; i < ARRAY_SIZE(values); i++) {
		values[i] = (uint16_t)(i * 259U);
	}
}

static void close_both(void *fixture)
{
	ARG_UNUSED(fixture);
	if (!stop) {
		stop = true;
		(void)k_thread_join(&slave_thread, K_MSEC(500));
	}
	omnimodbus_client_close(&master);
	omnimodbus_server_close(&slave);
}

/* This driver gives no transmit interrupt before a UART has sent a character. For the first UART that it
 * uses, it sends one itself, and QEMU puts that on the line. So both send one before the tests. */
static void *send_first(void)
{
	const struct device *first = DEVICE_DT_GET(DT_NODELABEL(uart1));

	/* Nobody would handle the interrupt. */
	const unsigned int key = irq_lock();

	uart_irq_tx_enable(first);
	uart_irq_tx_disable(first);
	irq_unlock(key);
	uart_poll_out(DEVICE_DT_GET(DT_NODELABEL(uart2)), 0U);
	return NULL;
}

ZTEST_SUITE(uart, NULL, send_first, open_both, close_both, NULL);

static void run_slave(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	while (!stop) {
		zassert_equal(omnimodbus_server_run(&slave, 100U), OMNIMODBUS_OK);
	}
}

/* Every bit pattern, short and long frames, and both directions. */
ZTEST(uart, test_two_threads)
{
	uint16_t read[ARRAY_SIZE(values)];

	stop = false;
	(void)k_thread_create(&slave_thread, slave_stack, K_THREAD_STACK_SIZEOF(slave_stack),
			      run_slave, NULL, NULL, NULL, K_PRIO_PREEMPT(1), 0, K_NO_WAIT);
	for (uint16_t i = 0U; i < EXCHANGES; i++) {
		enum omnimodbus_result result =
			omnimodbus_write_register(&master, UNIT, i, (uint16_t)(5000U + i));

		zassert_equal(result, OMNIMODBUS_OK, "write %u: %s", i,
			      omnimodbus_result_text(result));
		memset(read, 0, sizeof(read));
		result = omnimodbus_read_holding_registers(&master, UNIT, 0U, ARRAY_SIZE(read), read);
		zassert_equal(result, OMNIMODBUS_OK, "read %u: %s", i,
			      omnimodbus_result_text(result));
		zassert_equal(read[i], 5000U + i);
		zassert_mem_equal(read, values, sizeof(read));
	}
}

/* One thread and one poll call for both (API-4). */
ZTEST(uart, test_one_poll_call)
{
	for (uint16_t i = 0U; i < EXCHANGES; i++) {
		uint16_t value = 0U;
		const struct omnimodbus_request request = {
			.unit = UNIT,
			.function = OMNIMODBUS_READ_HOLDING_REGISTERS,
			.address = i,
			.quantity = 1U,
			.registers = &value};
		enum omnimodbus_result result = omnimodbus_client_start(&master, &request);
		unsigned int steps = 0U;

		zassert_equal(result, OMNIMODBUS_OK);
		while ((result = omnimodbus_client_step(&master)) == OMNIMODBUS_PENDING) {
			struct zsock_pollfd entries[2];
			uint64_t until_us;
			uint64_t time_us;
			size_t count;

			zassert_equal(omnimodbus_server_step(&slave), OMNIMODBUS_OK);
			count = omnimodbus_serial_poll_entries(&master_serial, entries, 2U);
			count += omnimodbus_serial_poll_entries(&slave_serial, &entries[count],
								2U - count);
			until_us = MIN(omnimodbus_client_deadline(&master),
				       omnimodbus_server_deadline(&slave));
			time_us = now_us();
			zassert_true(
				zsock_poll(entries, (int)count,
					   until_us > time_us
						   ? (int)((until_us - time_us) / MS + 1U)
						   : 0) >= 0,
				"errno %d", errno);
			steps++;
			zassert_true(steps < 200U, "nobody waits");
		}
		zassert_equal(result, OMNIMODBUS_OK, "read %u: %s", i,
			      omnimodbus_result_text(result));
		zassert_equal(value, values[i]);
	}
}
