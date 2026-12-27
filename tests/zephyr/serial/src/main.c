/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial transport on a UART with the time of a real line. The far end is the test.
 */
#include "station.h"
#include <errno.h>
#include <string.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#define PAUSE_US 5000U /* longer than the silence between two frames */
/* The line is released at most one character and two ticks after the last stop bit. The UART of the test
 * adds a tick, and so does the clock; the last one is for the emulated processor. */
#define RELEASE_MAX_US (LINE_CHARACTER_US + 500U)

struct omnimodbus_serial serial;
struct omnimodbus_server server;
struct omnimodbus_client client;
uint16_t registers[130];

extern const size_t size_of_serial;
size_t size_of_serial_in_cpp(void);
const size_t size_of_serial = sizeof(struct omnimodbus_serial);

static struct omnimodbus_server_connection connection;
static struct omnimodbus_tables tables = {
	.holding_registers = {registers, 0U, ARRAY_SIZE(registers)}};
static uint32_t request_age_ms;

#define PIN(name) GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), name##_gpios)

const struct omnimodbus_serial_settings line_settings = {.baud = LINE_BAUD};
static const struct omnimodbus_serial_settings with_pins = {
	.baud = LINE_BAUD, .driver_enable = PIN(driver_enable), .receiver_enable = PIN(receiver_enable)};
static const struct omnimodbus_serial_settings with_echo = {.baud = LINE_BAUD, .local_echo = true};

uint64_t now_us(void)
{
	return k_ticks_to_us_floor64((uint64_t)k_uptime_ticks());
}

void open_slave(const struct omnimodbus_serial_settings *settings)
{
	const struct omnimodbus_server_settings all = {
		.callbacks = &omnimodbus_table_callbacks,
		.context = &tables,
		.connections = &connection,
		.connection_count = 1U,
		.unit = UNIT,
		.request_age_ms = request_age_ms,
	};

	zassert_equal(omnimodbus_serial_zephyr(&serial, line_uart, settings), OMNIMODBUS_OK);
	zassert_equal(omnimodbus_server_open(&server, &serial.transport, &all), OMNIMODBUS_OK,
		      "errno %d", serial.transport.system_error);
	serve(10U);
}

void open_master(const struct omnimodbus_serial_settings *settings)
{
	const struct omnimodbus_client_settings all = {.reply_ms = 300U};

	zassert_equal(omnimodbus_serial_zephyr(&serial, line_uart, settings), OMNIMODBUS_OK);
	zassert_equal(omnimodbus_client_open(&client, &serial.transport, &all), OMNIMODBUS_OK);
}

void serve(uint32_t ms)
{
	const uint64_t end_us = now_us() + (uint64_t)ms * MS;
	unsigned int steps = 0U;

	while (now_us() < end_us) {
		zassert_equal(omnimodbus_server_run(&server,
						    (uint32_t)((end_us - now_us()) / MS) + 1U),
			      OMNIMODBUS_OK, "errno %d", serial.transport.system_error);
		steps++;
		zassert_true(steps < 1000U, "the slave always has something to do");
	}
}

size_t finish(uint8_t *frame, uint8_t unit, size_t pdu_length)
{
	return omnimodbus_rtu_frame_finish(frame, OMNIMODBUS_RTU_FRAME_MAX, unit,
					   OMNIMODBUS_RTU_UNIT_MAX, pdu_length);
}

static size_t make_request(uint8_t *frame, uint8_t unit, uint8_t function, uint16_t address,
			   uint16_t value)
{
	frame[1] = function;
	frame[2] = (uint8_t)(address >> 8);
	frame[3] = (uint8_t)address;
	frame[4] = (uint8_t)(value >> 8);
	frame[5] = (uint8_t)value;
	return finish(frame, unit, 5U);
}

void put_request(uint8_t unit, uint8_t function, uint16_t address, uint16_t value)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_request(frame, unit, function, address, value);

	line_put(frame, length, PAUSE_US, 0);
}

void check_sent(uint8_t unit, const uint8_t *pdu, size_t pdu_length)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	size_t length;

	memcpy(&frame[1], pdu, pdu_length);
	length = finish(frame, unit, pdu_length);
	zassert_equal(line_sent_count, length, "%zu bytes sent", line_sent_count);
	for (size_t i = 0U; i < length; i++) {
		zassert_equal(line_sent[i].byte, frame[i], "byte %zu is %02x", i, line_sent[i].byte);
	}
	line_sent_count = 0U;
}

/* The slave still answers a good request within this time. */
static void check_answers_within(uint32_t ms)
{
	static const uint8_t reply[] = {3U, 2U, 0x12U, 0x34U};

	line_sent_count = 0U;
	registers[7] = 0x1234U;
	put_request(UNIT, 3U, 7U, 1U);
	line_flush();
	serve(ms);
	check_sent(UNIT, reply, sizeof(reply));
}

static void check_answers(void)
{
	check_answers_within(30U);
}

static bool driver_is_on(void)
{
	return gpio_emul_output_get_dt(&with_pins.driver_enable) == 1;
}

static bool receiver_is_on(void)
{
	return gpio_emul_output_get_dt(&with_pins.receiver_enable) == 0;
}

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	line_reset();
	memset(registers, 0, sizeof(registers));
	request_age_ms = 0U;
}

static void after(void *fixture)
{
	ARG_UNUSED(fixture);
	omnimodbus_client_close(&client);
	omnimodbus_server_close(&server);
}

ZTEST_SUITE(serial, NULL, NULL, before, after, NULL);

/* The object and the port */

ZTEST(serial, test_header_in_cpp)
{
	zassert_equal(size_of_serial_in_cpp(), size_of_serial);
}

static enum omnimodbus_result prepare(const struct omnimodbus_serial_settings settings)
{
	return omnimodbus_serial_zephyr(&serial, line_uart, &settings);
}

ZTEST(serial, test_wrong_arguments)
{
	zassert_equal(omnimodbus_serial_zephyr(NULL, line_uart, NULL), OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(omnimodbus_serial_zephyr(&serial, NULL, NULL), OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(prepare((struct omnimodbus_serial_settings){.stop_bits = 3U}),
		      OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(prepare((struct omnimodbus_serial_settings){.parity = 3}),
		      OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(prepare((struct omnimodbus_serial_settings){.mode = 2}),
		      OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(prepare((struct omnimodbus_serial_settings){.piece_gap_ms = UINT32_MAX}),
		      OMNIMODBUS_ERROR_ARGUMENT);
	zassert_equal(prepare((struct omnimodbus_serial_settings){.silence_us = UINT32_MAX}),
		      OMNIMODBUS_ERROR_ARGUMENT);
	/* No echo comes while the receiver is off. */
	zassert_equal(prepare((struct omnimodbus_serial_settings){
			      .receiver_enable = PIN(receiver_enable), .local_echo = true}),
		      OMNIMODBUS_ERROR_ARGUMENT);
	/* Either the driver switches the transceiver or the library. */
	zassert_equal(prepare((struct omnimodbus_serial_settings){
			      .mode = OMNIMODBUS_SERIAL_RS485, .driver_enable = PIN(driver_enable)}),
		      OMNIMODBUS_ERROR_ARGUMENT);
	zassert_is_null(serial.transport.ops);
	zassert_equal(omnimodbus_client_open(&client, &serial.transport, NULL),
		      OMNIMODBUS_ERROR_ARGUMENT);
}

ZTEST(serial, test_times_of_the_line)
{
	zassert_equal(omnimodbus_serial_zephyr(&serial, line_uart, NULL), OMNIMODBUS_OK);
	zassert_equal(serial.transport.framing, OMNIMODBUS_FRAMING_RTU);
	zassert_equal(serial.transport.channel_count, 1U);
	zassert_true(serial.transport.knows_arrival);
	/* 11 bits at 19200 baud, and 3.5 times that. One tick of 100 us more. */
	zassert_equal(serial.transport.character_us, 573U);
	zassert_equal(serial.transport.silence_us, 2200U);
	zassert_equal(serial.transport.piece_gap_us, 2200U);

	zassert_equal(prepare((struct omnimodbus_serial_settings){.baud = 115200U}), OMNIMODBUS_OK);
	zassert_equal(serial.transport.silence_us, 1900U); /* 1750 */
	zassert_equal(prepare((struct omnimodbus_serial_settings){
			      .baud = 115200U, .silence_us = 3000U, .piece_gap_ms = 20U}),
		      OMNIMODBUS_OK);
	zassert_equal(serial.transport.silence_us, 3100U);
	zassert_equal(serial.transport.piece_gap_us, 20100U);
}

static enum omnimodbus_result open_with(const struct omnimodbus_serial_settings settings)
{
	enum omnimodbus_result result;

	zassert_equal(prepare(settings), OMNIMODBUS_OK);
	result = serial.transport.ops->open(serial.transport.context);
	serial.transport.ops->close(serial.transport.context, 0U);
	zassert_true(line_is_released());
	return result;
}

static void check_settings(uint32_t baud, uint8_t parity, uint8_t stop_bits, uint8_t flow_ctrl)
{
	zassert_equal(line_driver.settings.baudrate, baud);
	zassert_equal(line_driver.settings.parity, parity);
	zassert_equal(line_driver.settings.stop_bits, stop_bits);
	zassert_equal(line_driver.settings.data_bits, UART_CFG_DATA_BITS_8);
	zassert_equal(line_driver.settings.flow_ctrl, flow_ctrl);
}

ZTEST(serial, test_open_sets_the_line)
{
	zassert_equal(open_with((struct omnimodbus_serial_settings){0}), OMNIMODBUS_OK);
	check_settings(19200U, UART_CFG_PARITY_EVEN, UART_CFG_STOP_BITS_1, UART_CFG_FLOW_CTRL_NONE);
	zassert_equal(open_with((struct omnimodbus_serial_settings){
			      .baud = 9600U, .parity = OMNIMODBUS_PARITY_ODD}),
		      OMNIMODBUS_OK);
	check_settings(9600U, UART_CFG_PARITY_ODD, UART_CFG_STOP_BITS_1, UART_CFG_FLOW_CTRL_NONE);
	zassert_equal(open_with((struct omnimodbus_serial_settings){
			      .baud = 115200U,
			      .parity = OMNIMODBUS_PARITY_NONE,
			      .stop_bits = 2U,
			      .mode = OMNIMODBUS_SERIAL_RS485}),
		      OMNIMODBUS_OK);
	check_settings(115200U, UART_CFG_PARITY_NONE, UART_CFG_STOP_BITS_2,
		       UART_CFG_FLOW_CTRL_RS485);
}

ZTEST(serial, test_driver_refuses_the_settings)
{
	const struct omnimodbus_serial_settings all = {0};

	line_driver.configure_result = -ENOTSUP;
	zassert_equal(open_with(all), OMNIMODBUS_ERROR_NOT_SUPPORTED);
	line_driver.configure_result = -EINVAL;
	zassert_equal(open_with(all), OMNIMODBUS_ERROR_NOT_SUPPORTED);
	line_driver.configure_result = -EIO;
	zassert_equal(open_with(all), OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(serial.transport.system_error, EIO);
}

ZTEST(serial, test_driver_without_configure)
{
	const struct omnimodbus_serial_settings rs485 = {.mode = OMNIMODBUS_SERIAL_RS485};

	line_driver.can_configure = false;
	line_driver.settings = (struct uart_config){.baudrate = 19200U,
						    .parity = UART_CFG_PARITY_EVEN,
						    .stop_bits = UART_CFG_STOP_BITS_1,
						    .data_bits = UART_CFG_DATA_BITS_8,
						    .flow_ctrl = UART_CFG_FLOW_CTRL_NONE};
	/* The devicetree has set the line as it must be. */
	zassert_equal(open_with((struct omnimodbus_serial_settings){0}), OMNIMODBUS_OK);
	zassert_equal(open_with((struct omnimodbus_serial_settings){.baud = 9600U}),
		      OMNIMODBUS_ERROR_NOT_SUPPORTED);
	zassert_equal(open_with(rs485), OMNIMODBUS_ERROR_NOT_SUPPORTED);
	/* Nobody can tell, but RS-485 needs the driver. */
	line_driver.can_tell_settings = false;
	zassert_equal(open_with((struct omnimodbus_serial_settings){0}), OMNIMODBUS_OK);
	zassert_equal(open_with(rs485), OMNIMODBUS_ERROR_NOT_SUPPORTED);
}

ZTEST(serial, test_open_twice)
{
	open_slave(&line_settings);
	zassert_equal(serial.transport.ops->open(serial.transport.context),
		      OMNIMODBUS_ERROR_ARGUMENT);
	check_answers();
}

/* Receiving */

ZTEST(serial, test_slave_answers)
{
	static const uint8_t reply[] = {3U, 4U, 0x00U, 0x0BU, 0x00U, 0x16U};
	uint64_t silence_us;

	registers[10] = 11U;
	registers[11] = 22U;
	open_slave(&line_settings);
	put_request(UNIT, 3U, 10U, 2U);
	serve(50U);
	/* 3.5 characters after the request (SER-2), and at most one character later. */
	silence_us = line_sent[0].start_us - line_put_end_us();
	zassert_between_inclusive(silence_us, 3850U, 3850U + LINE_CHARACTER_US, "%u us",
				  (uint32_t)silence_us);
	check_sent(UNIT, reply, sizeof(reply));
}

/* A write request in two parts. The time runs from the end of one character to the end of the next.
 * Returns whether the slave has carried it out. */
static bool takes_after_gap(uint32_t gap_us)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_request(frame, UNIT, 6U, 1U, 77U);

	registers[1] = 0U;
	line_put(frame, 3U, 20U * MS, 0);
	line_put(&frame[3], length - 3U, gap_us - LINE_CHARACTER_US, 0);
	serve(80U);
	return registers[1] == 77U;
}

ZTEST(serial, test_silence_ends_a_frame)
{
	const struct omnimodbus_serial_settings longer = {.baud = LINE_BAUD, .silence_us = 9000U};

	open_slave(&line_settings);
	zassert_true(takes_after_gap(LINE_CHARACTER_US));
	zassert_true(takes_after_gap(3800U));
	zassert_false(takes_after_gap(4200U));
	omnimodbus_server_close(&server);

	open_slave(&longer);
	zassert_true(takes_after_gap(8900U));
	zassert_false(takes_after_gap(9300U));
}

ZTEST(serial, test_no_answer_to_bad_frames)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_request(frame, UNIT, 6U, 1U, 77U);

	open_slave(&line_settings);
	/* Another unit. */
	put_request(OTHER, 6U, 1U, 77U);
	serve(50U);
	zassert_equal(line_sent_count, 0U);
	if (IS_ENABLED(CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK)) {
		/* A parity error, although the checksum fits. */
		line_put(frame, length, PAUSE_US, UART_ERROR_PARITY);
		serve(50U);
		line_put(frame, 4U, PAUSE_US, UART_ERROR_FRAMING);
		line_put(&frame[4], length - 4U, 0U, 0);
		serve(50U);
		zassert_equal(line_sent_count, 0U);
	}
	/* A wrong checksum. */
	frame[length - 1U] ^= 1U;
	line_put(frame, length, PAUSE_US, 0);
	serve(50U);
	zassert_equal(line_sent_count, 0U);
	zassert_equal(registers[1], 0U);
	check_answers();
}

ZTEST(serial, test_driver_without_error_check)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_request(frame, UNIT, 6U, 1U, 77U);

	line_driver.can_check_errors = false;
	open_slave(&line_settings);
	check_answers();
	frame[4] ^= 1U;
	line_put(frame, length, PAUSE_US, UART_ERROR_PARITY);
	serve(50U);
	zassert_equal(registers[1], 0U);
	check_answers();
}

/* The error is in the last byte, so nothing comes after it in which the library could still see it. */
ZTEST(serial, test_drivers_that_tell_an_error_once)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_request(frame, UNIT, 6U, 1U, 77U);

	Z_TEST_SKIP_IFNDEF(CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK);
	open_slave(&line_settings);
	for (unsigned int i = 0U; i < 3U; i++) {
		line_driver.errors_of_last = i > 0U;
		line_driver.keeps_errors = i == 2U;
		line_driver.read_clears_errors = i == 0U;
		line_put(frame, length, PAUSE_US, UART_ERROR_PARITY);
		serve(50U);
		zassert_equal(registers[1], 0U, "driver %u", i);
		/* And the first byte of this one is good. */
		check_answers();
	}
}

/* Some drivers report an error until the program ends. It may not damage every frame after it. */
ZTEST(serial, test_driver_keeps_the_errors)
{
	static const int kinds[] = {UART_ERROR_OVERRUN, UART_ERROR_PARITY,
				    UART_ERROR_FRAMING | UART_BREAK};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_request(frame, UNIT, 6U, 1U, 77U);

	Z_TEST_SKIP_IFNDEF(CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK);
	line_driver.keeps_errors = true;
	open_slave(&line_settings);
	for (size_t i = 0U; i < ARRAY_SIZE(kinds); i++) {
		line_put(frame, length, PAUSE_US, kinds[i]);
		serve(50U);
		zassert_equal(registers[1], 0U, "kind %zu", i);
		check_answers();
		check_answers();
	}
}

ZTEST(serial, test_broadcast)
{
	open_slave(&line_settings);
	put_request(OMNIMODBUS_RTU_BROADCAST, 6U, 1U, 77U);
	serve(50U);
	zassert_equal(registers[1], 77U);
	zassert_equal(line_sent_count, 0U);
	check_answers();
}

/* More bytes than the ring holds, without a pause of the thread. */
static size_t put_long_frames(void)
{
	static uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	size_t length;

	memset(frame, 0x55, sizeof(frame));
	frame[1] = 3U;
	frame[2] = 250U;
	length = finish(frame, OTHER, 252U);
	zassert_equal(length, 255U);
	line_put(frame, length, PAUSE_US, 0);

	frame[1] = 16U;
	frame[2] = 0U;
	frame[3] = 20U;
	frame[4] = 0U;
	frame[5] = 100U;
	frame[6] = 200U;
	for (size_t i = 0U; i < 200U; i++) {
		frame[7U + i] = (uint8_t)i;
	}
	length = finish(frame, UNIT, 206U);
	zassert_equal(length, 209U);
	line_put(frame, length, 4500U - LINE_CHARACTER_US, 0);
	return 464U;
}

ZTEST(serial, test_two_long_frames)
{
	static const uint8_t reply[] = {16U, 0U, 20U, 0U, 100U};

	open_slave(&line_settings);
	(void)put_long_frames();
	serve(600U);
	zassert_equal(registers[20], 0x0001U);
	zassert_equal(registers[119], 0xC6C7U);
	check_sent(UNIT, reply, sizeof(reply));
}

/* The ring holds the longest frame, so a program that is busy for so long only replies later. */
ZTEST(serial, test_long_frame_while_the_program_is_busy)
{
	static const uint8_t reply[] = {16U, 0U, 0U, 0U, OMNIMODBUS_WRITE_REGISTERS_MAX};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX] = {
		0U, 16U, 0U, 0U, 0U, OMNIMODBUS_WRITE_REGISTERS_MAX,
		2U * OMNIMODBUS_WRITE_REGISTERS_MAX};
	size_t length;

	if (CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE < OMNIMODBUS_RTU_FRAME_MAX) {
		ztest_test_skip();
	}
	for (size_t i = 0U; i < 2U * OMNIMODBUS_WRITE_REGISTERS_MAX; i++) {
		frame[7U + i] = (uint8_t)i;
	}
	length = finish(frame, UNIT, 6U + 2U * OMNIMODBUS_WRITE_REGISTERS_MAX);
	open_slave(&line_settings);
	line_put(frame, length, 0U, 0);
	line_flush();
	k_msleep(10);
	serve(50U);
	zassert_equal(registers[0], 0x0001U);
	zassert_equal(registers[OMNIMODBUS_WRITE_REGISTERS_MAX - 1U], 0xF4F5U);
	check_sent(UNIT, reply, sizeof(reply));
}

ZTEST(serial, test_thread_is_late)
{
	open_slave(&line_settings);
	(void)put_long_frames();
	line_flush();
	k_msleep(10);
	serve(50U);
	zassert_equal(line_sent_count, 0U);
	zassert_equal(registers[20], 0U);
	check_answers();
}

ZTEST(serial, test_request_is_too_old)
{
	open_slave(&line_settings);
	put_request(UNIT, 6U, 1U, 77U);
	line_flush();
	k_msleep(510);
	serve(50U);
	zassert_equal(registers[1], 0U);
	put_request(UNIT, 6U, 1U, 77U);
	line_flush();
	k_msleep(480);
	serve(50U);
	zassert_equal(registers[1], 77U);
	zassert_equal(line_sent_count, 8U);
}

/* The good bytes come first and unmarked, and then the mark for those that were lost. */
ZTEST(serial, test_ring_is_full)
{
	static uint8_t sent[CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE + 5U];
	uint8_t bytes[sizeof(sent)];
	const struct omnimodbus_transport_ops *ops;
	struct omnimodbus_received received;

	for (size_t i = 0U; i < sizeof(sent); i++) {
		sent[i] = (uint8_t)i;
	}
	zassert_equal(prepare(line_settings), OMNIMODBUS_OK);
	ops = serial.transport.ops;
	zassert_equal(ops->open(&serial), OMNIMODBUS_OK);
	line_put(sent, sizeof(sent), 0U, 0);
	line_flush();
	zassert_equal(ops->receive(&serial, 0U, bytes, 10U, &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 10U);
	zassert_false(received.damaged);
	zassert_equal(ops->receive(&serial, 0U, &bytes[10], sizeof(bytes), &received),
		      OMNIMODBUS_OK);
	zassert_equal(received.count, CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE - 10U);
	zassert_false(received.damaged);
	zassert_equal(received.last_byte_us, line_put_end_us());
	zassert_mem_equal(bytes, sent, CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE);
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 0U);
	zassert_true(received.damaged);
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 0U);
	zassert_false(received.damaged);
	ops->close(&serial, 0U);
}

/* Bytes that are damaged stay marked, also if they are not all taken at once. */
ZTEST(serial, test_two_damaged_bytes)
{
	static const uint8_t sent[] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
	uint8_t bytes[sizeof(sent)];
	const struct omnimodbus_transport_ops *ops;
	struct omnimodbus_received received;

	Z_TEST_SKIP_IFNDEF(CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK);
	zassert_equal(prepare(line_settings), OMNIMODBUS_OK);
	ops = serial.transport.ops;
	zassert_equal(ops->open(&serial), OMNIMODBUS_OK);
	line_put(sent, 3U, 0U, UART_ERROR_PARITY);
	line_put(&sent[3], 4U, 0U, UART_ERROR_PARITY);
	line_put(&sent[7], 1U, 0U, 0);
	line_flush();
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 2U);
	zassert_false(received.damaged);
	/* 4, 5 and 6 are clean, but the frame that they belong to is not. */
	zassert_equal(ops->receive(&serial, 0U, bytes, 1U, &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 1U);
	zassert_true(received.damaged);
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 3U);
	zassert_equal(bytes[2], 8U);
	zassert_true(received.damaged);
	zassert_equal(ops->receive(&serial, 0U, bytes, sizeof(bytes), &received), OMNIMODBUS_OK);
	zassert_equal(received.count, 0U);
	zassert_false(received.damaged);
	ops->close(&serial, 0U);
}

/* Sending */

/* What comes in while the port sends wakes the thread when the line is silent after that. */
ZTEST(serial, test_bytes_while_sending)
{
	static const uint8_t frame[] = {1U, 2U, 3U, 4U};
	const struct omnimodbus_transport_ops *ops;
	uint64_t start_us;
	size_t count = 0U;

	line_echo(true);
	zassert_equal(prepare(with_echo), OMNIMODBUS_OK);
	ops = serial.transport.ops;
	zassert_equal(ops->open(&serial), OMNIMODBUS_OK);
	zassert_equal(ops->send(&serial, 0U, frame, sizeof(frame), &count), OMNIMODBUS_OK);
	zassert_equal(count, sizeof(frame));
	/* The port does not take a second frame. */
	zassert_equal(ops->send(&serial, 0U, frame, sizeof(frame), &count), OMNIMODBUS_OK);
	zassert_equal(count, 0U);
	while (!ops->sent(&serial, 0U)) {
		k_usleep(100);
	}
	ops->want(&serial, 0U, OMNIMODBUS_WANT_RECEIVE);
	/* The end of sending has woken it already. */
	ops->wait(&serial, now_us());
	start_us = now_us();
	ops->wait(&serial, start_us + 100U * MS);
	zassert_true(now_us() - start_us <= 5U * MS);
	ops->close(&serial, 0U);
}

/* Runs the slave until it has sent so many bytes, without sleeping. */
static void serve_until_sent(size_t count)
{
	const uint64_t end_us = now_us() + 500U * MS;

	while (line_sent_count < count) {
		zassert_true(now_us() < end_us, "%zu bytes sent", line_sent_count);
		zassert_equal(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		k_busy_wait(20U);
	}
}

/* The time from the last stop bit to the release of the line. */
static uint32_t release_after(size_t count)
{
	serve_until_sent(count);
	while (driver_is_on()) {
		zassert_true(now_us() < line_sent[count - 1U].end_us + 100U * MS);
		k_busy_wait(20U);
	}
	return (uint32_t)(now_us() - line_sent[count - 1U].end_us);
}

ZTEST(serial, test_pins_of_the_transceiver)
{
	static const uint8_t reply[] = {6U, 0U, 1U, 0U, 77U};
	uint32_t release_us;

	open_slave(&with_pins);
	zassert_false(driver_is_on());
	zassert_true(receiver_is_on());
	put_request(UNIT, 6U, 1U, 77U);
	/* Noise while the slave sends. The receiver is off, so it does not matter. */
	line_put(reply, 1U, 8U * MS, 0);
	release_us = release_after(8U);
	zassert_true(release_us <= RELEASE_MAX_US, "%u us", release_us);
	zassert_true(receiver_is_on());
	for (size_t i = 0U; i < 8U; i++) {
		zassert_true(line_sent[i].driver_on, "byte %zu", i);
		zassert_false(line_sent[i].receiver_on, "byte %zu", i);
	}
	check_sent(UNIT, reply, sizeof(reply));
	check_answers();
	omnimodbus_server_close(&server);
	zassert_false(driver_is_on());
}

/* Fills the registers and gives the reply to a request for 125 of them. */
static void make_long_reply(uint8_t reply[2U + 250U])
{
	reply[0] = 3U;
	reply[1] = 250U;
	for (size_t i = 0U; i < 125U; i++) {
		registers[i] = (uint16_t)(i * 259U);
		reply[2U + 2U * i] = (uint8_t)(registers[i] >> 8);
		reply[3U + 2U * i] = (uint8_t)registers[i];
	}
}

/* A long reply through the pins of the transceiver. */
static void check_long_reply(void)
{
	uint8_t reply[2U + 250U];
	uint32_t release_us;

	make_long_reply(reply);
	put_request(UNIT, 3U, 0U, 125U);
	release_us = release_after(255U);
	zassert_true(release_us <= RELEASE_MAX_US, "%u us", release_us);
	zassert_true(line_sent[254].driver_on);
	check_sent(UNIT, reply, sizeof(reply));
}

ZTEST(serial, test_long_reply_with_small_fifo)
{
	line_driver.fifo = 1U;
	open_slave(&with_pins);
	check_long_reply();
	line_driver.fifo = 16U;
	check_answers();
}

ZTEST(serial, test_uart_ends_later_than_calculated)
{
	uint32_t release_us;

	line_driver.busy_us = 5U * MS;
	open_slave(&with_pins);
	put_request(UNIT, 6U, 1U, 77U);
	release_us = release_after(8U);
	zassert_between_inclusive(release_us, 5000U, 5000U + RELEASE_MAX_US, "%u us",
				  release_us);
	check_answers();
}

ZTEST(serial, test_driver_cannot_tell_the_end)
{
	uint32_t release_us;

	line_driver.can_complete = false;
	open_slave(&with_pins);
	put_request(UNIT, 6U, 1U, 77U);
	release_us = release_after(8U);
	/* Two characters after the calculated end. */
	zassert_between_inclusive(release_us, 2U * LINE_CHARACTER_US - 200U,
				  2U * LINE_CHARACTER_US + 400U, "%u us", release_us);
	check_answers();
}

/* Each byte reaches the UART late, so the frame takes longer than its characters. */
ZTEST(serial, test_driver_cannot_tell_the_end_and_is_late)
{
	line_driver.can_complete = false;
	line_driver.fifo = 1U;
	line_driver.gap_us = 1000U;
	open_slave(&with_pins);
	put_request(UNIT, 6U, 1U, 77U);
	(void)release_after(8U);
	zassert_true(line_sent[7].end_us - line_sent[0].start_us > 15U * MS);
	zassert_true(line_sent[7].driver_on);
}

/* Some drivers call the handler in uart_irq_tx_enable(), so the library may hold no lock there. */
ZTEST(serial, test_driver_calls_the_handler_at_once)
{
	line_driver.calls_at_once = true;
	line_driver.busy_us = 5U * MS;
	open_slave(&with_pins);
	check_answers();
	check_answers();
}

/* Sends a long reply and returns the longest time of a step. */
static uint32_t longest_step(void)
{
	const uint64_t end_us = now_us() + 500U * MS;
	uint32_t longest_us = 0U;

	put_request(UNIT, 3U, 0U, 125U);
	while (line_sent_count < 255U) {
		const uint64_t start_us = now_us();

		zassert_true(start_us < end_us, "%zu bytes sent", line_sent_count);
		zassert_equal(omnimodbus_server_step(&server), OMNIMODBUS_OK);
		longest_us = MAX(longest_us, (uint32_t)(now_us() - start_us));
		k_busy_wait(100U);
	}
	return longest_us;
}

/* Others call it until it disables the interrupt. No call may wait for the frame (QUA-1). */
ZTEST(serial, test_driver_calls_the_handler_until_disabled)
{
	static const size_t fifos[] = {16U, 4U, 2U};
	uint8_t reply[2U + 250U];

	line_driver.calls_until_disabled = true;
	open_slave(&with_pins);
	make_long_reply(reply);
	for (size_t i = 0U; i < ARRAY_SIZE(fifos); i++) {
		uint32_t longest_us;

		line_driver.fifo = fifos[i];
		longest_us = longest_step();
		/* The frame takes 280 ms. The emulated board computes for half of this limit. */
		zassert_true(longest_us <= 3U * MS, "a step takes %u us", longest_us);
		for (size_t k = 1U; k < 255U; k++) {
			zassert_true(line_sent[k].start_us - line_sent[k - 1U].end_us <= 100U,
				     "a gap before byte %zu", k);
		}
		check_sent(UNIT, reply, sizeof(reply));
		serve(20U);
	}
	registers[7] = 0U;
	check_answers();
}

static K_SEM_DEFINE(other_starts, 0, 1);
static K_THREAD_STACK_DEFINE(other_stack, 1024);
static struct k_thread other_thread;

static void wake_other(void)
{
	k_sem_give(&other_starts);
}

/* Takes the processor for longer than the library waits for a UART that does not send, and for longer
 * than its FIFO lasts. */
static void run_other(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		(void)k_sem_take(&other_starts, K_FOREVER);
		k_busy_wait(60U * MS);
	}
}

/* Starts the other thread, which is more urgent than this one from now on. Returns the priority that
 * this one had. */
static int start_other(void)
{
	const int priority = k_thread_priority_get(k_current_get());

	(void)k_thread_create(&other_thread, other_stack, K_THREAD_STACK_SIZEOF(other_stack),
			      run_other, NULL, NULL, NULL, K_PRIO_PREEMPT(1), 0, K_NO_WAIT);
	k_thread_priority_set(k_current_get(), K_PRIO_PREEMPT(5));
	return priority;
}

static void stop_other(int priority)
{
	k_thread_abort(&other_thread);
	k_thread_priority_set(k_current_get(), priority);
}

/* An urgent thread comes when the frame has been given to the port, but its interrupt is still off. */
ZTEST(serial, test_other_thread_when_sending_begins)
{
	const int priority = start_other();

	line_driver.before_enable = wake_other;
	open_slave(&with_pins);
	check_answers_within(100U);
	check_answers_within(100U);
	/* A driver that looks at the UART only now and then still gets its time after that. */
	line_driver.begin_us = 3U * MS;
	check_answers_within(100U);
	line_driver.begin_us = 0U;
	line_driver.calls_until_disabled = true;
	check_answers_within(100U);
	check_answers_within(100U);
	stop_other(priority);
}

/* It comes between two calls of a driver that calls the handler in a loop. The interrupt then fills the
 * UART several times. After that, the timer must still come before the FIFO is empty. */
ZTEST(serial, test_other_thread_between_two_calls)
{
	const int priority = start_other();
	uint8_t reply[2U + 250U];

	line_driver.calls_until_disabled = true;
	line_driver.after_first_call = wake_other;
	open_slave(&with_pins);
	make_long_reply(reply);
	put_request(UNIT, 3U, 0U, 125U);
	serve_until_sent(255U);
	for (size_t i = 1U; i < 255U; i++) {
		zassert_true(line_sent[i].start_us - line_sent[i - 1U].end_us <= 100U,
			     "a gap before byte %zu", i);
	}
	check_sent(UNIT, reply, sizeof(reply));
	stop_other(priority);
}

/* The slave must give up the line and report the fault. */
static void check_fault(void)
{
	const uint64_t start_us = now_us();
	enum omnimodbus_result result;

	put_request(UNIT, 6U, 1U, 77U);
	do {
		result = omnimodbus_server_run(&server, 10U);
		zassert_true(now_us() < start_us + 200U * MS);
	} while (result == OMNIMODBUS_OK);
	zassert_equal(result, OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(serial.transport.system_error, EIO);
	zassert_false(driver_is_on());
	zassert_true(line_is_released());
}

ZTEST(serial, test_uart_does_not_send)
{
	line_driver.stuck = true;
	open_slave(&with_pins);
	check_fault();
}

/* The same when only the timer goes on with the frame. */
ZTEST(serial, test_uart_does_not_send_and_the_driver_calls)
{
	line_driver.stuck = true;
	line_driver.calls_until_disabled = true;
	line_driver.fifo = 4U;
	open_slave(&with_pins);
	check_fault();
	/* Now the UART takes nothing at all, because it is still full. */
	line_sent_count = 0U;
	omnimodbus_server_close(&server);
	open_slave(&with_pins);
	check_fault();
}

ZTEST(serial, test_uart_never_interrupts)
{
	line_driver.no_send_interrupt = true;
	open_slave(&with_pins);
	check_fault();
}

ZTEST(serial, test_close_while_sending)
{
	uint64_t start_us;

	open_slave(&with_pins);
	put_request(UNIT, 3U, 0U, 100U);
	serve_until_sent(30U);
	zassert_true(driver_is_on());
	start_us = now_us();
	omnimodbus_server_close(&server);
	zassert_true(now_us() - start_us <= MS, "close waits");
	zassert_false(driver_is_on());
	zassert_true(line_is_released());
	/* Nothing may use the object now. */
	memset(&serial, 0xA5, sizeof(serial));
	k_msleep(300);
	line_sent_count = 0U;
	open_slave(&with_pins);
	check_answers();
}

ZTEST(serial, test_echo)
{
	static const uint8_t reply[] = {6U, 0U, 1U, 0U, 77U};

	line_echo(true);
	open_slave(&with_echo);
	put_request(UNIT, 6U, 1U, 77U);
	serve(200U);
	/* The echo equals a request to write again. */
	check_sent(UNIT, reply, sizeof(reply));
	check_answers();
}

/* With short.conf, it is longer than the ring. */
ZTEST(serial, test_long_echo)
{
	static const struct omnimodbus_serial_settings with_long_gap = {
		.baud = LINE_BAUD, .local_echo = true, .piece_gap_ms = 30U};
	uint8_t reply[2U + 250U];

	line_echo(true);
	open_slave(&with_long_gap);
	serve(30U);
	make_long_reply(reply);
	put_request(UNIT, 3U, 0U, 125U);
	serve_until_sent(255U);
	/* The master asks again at once, and the slave has not lost its step. */
	put_request(UNIT, 3U, 0U, 125U);
	serve(20U);
	zassert_true(line_sent_count > 255U);
	line_sent_count = 0U;
	serve(350U);
	check_answers();
}

/* The master */

/* Reads one register. The far end sends the bytes when it has the request. */
static enum omnimodbus_result ask(const uint8_t *bytes, size_t length, uint32_t pause_us, int errors,
				  uint16_t *value)
{
	const struct omnimodbus_request read = {.unit = UNIT,
						.function = OMNIMODBUS_READ_HOLDING_REGISTERS,
						.address = 5U,
						.quantity = 1U,
						.registers = value};
	enum omnimodbus_result result = omnimodbus_client_start(&client, &read);
	bool replied = false;

	zassert_equal(result, OMNIMODBUS_OK);
	line_sent_count = 0U;
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		uint64_t until_us = omnimodbus_client_deadline(&client);

		if (!replied) {
			until_us = MIN(until_us, now_us() + MS);
			if (line_sent_count == 8U) {
				replied = true;
				if (length > 0U) {
					line_put(bytes, length, pause_us, errors);
				}
			}
		}
		serial.transport.ops->wait(serial.transport.context, until_us);
	}
	return result;
}

static size_t make_reply(uint8_t *frame, uint16_t value)
{
	frame[1] = 3U;
	frame[2] = 2U;
	frame[3] = (uint8_t)(value >> 8);
	frame[4] = (uint8_t)value;
	return finish(frame, UNIT, 4U);
}

ZTEST(serial, test_master_reads)
{
	static const uint8_t request[] = {3U, 0U, 5U, 0U, 1U};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_reply(frame, 4711U);
	uint16_t value = 0U;

	open_master(&with_pins);
	zassert_equal(ask(frame, length, PAUSE_US, 0, &value), OMNIMODBUS_OK);
	zassert_equal(value, 4711U);
	check_sent(UNIT, request, sizeof(request));
	/* And again, after the silence that must be between two frames. */
	(void)make_reply(frame, 12U);
	zassert_equal(ask(frame, length, PAUSE_US, 0, &value), OMNIMODBUS_OK);
	zassert_equal(value, 12U);
	zassert_true(line_sent[0].start_us > now_us() - 500U * MS);
}

/* With short.conf, the echo of the request is longer than the ring. */
ZTEST(serial, test_master_writes_with_echo)
{
	static const uint16_t values[OMNIMODBUS_WRITE_REGISTERS_MAX] = {1U, 2U, 3U};
	const struct omnimodbus_request write = {.unit = UNIT,
						 .function = OMNIMODBUS_WRITE_MULTIPLE_REGISTERS,
						 .address = 0U,
						 .quantity = ARRAY_SIZE(values),
						 .write_registers = values};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX] = {0U, 16U, 0U, 0U, 0U, ARRAY_SIZE(values)};
	const size_t length = finish(frame, UNIT, 5U);
	bool replied = false;
	enum omnimodbus_result result;

	line_echo(true);
	open_master(&with_echo);
	zassert_equal(omnimodbus_client_start(&client, &write), OMNIMODBUS_OK);
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		if (!replied && line_sent_count == 9U + 2U * ARRAY_SIZE(values)) {
			replied = true;
			line_put(frame, length, PAUSE_US, 0);
		}
		serial.transport.ops->wait(serial.transport.context,
					   MIN(omnimodbus_client_deadline(&client), now_us() + MS));
	}
	zassert_equal(result, OMNIMODBUS_OK, "%x", result);
}

ZTEST(serial, test_master_without_reply)
{
	uint16_t value;
	const uint64_t start_us = now_us();

	open_master(&line_settings);
	zassert_equal(ask(NULL, 0U, 0U, 0, &value), OMNIMODBUS_ERROR_TIMEOUT);
	zassert_between_inclusive((uint32_t)(now_us() - start_us), 300U * MS, 330U * MS);
}

ZTEST(serial, test_master_gets_a_damaged_reply)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_reply(frame, 4711U);
	uint16_t value;

	Z_TEST_SKIP_IFNDEF(CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK);
	open_master(&line_settings);
	zassert_equal(ask(frame, length, PAUSE_US, UART_ERROR_PARITY, &value),
		      OMNIMODBUS_ERROR_LINE);
	zassert_equal(ask(frame, length, PAUSE_US, 0, &value), OMNIMODBUS_OK);
}

ZTEST(serial, test_noise_after_a_good_reply)
{
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_reply(frame, 4711U);
	uint16_t value = 0U;

	open_master(&line_settings);
	frame[length] = 0U;
	zassert_equal(ask(frame, length + 1U, PAUSE_US, UART_BREAK, &value), OMNIMODBUS_OK);
	zassert_equal(value, 4711U);
}

ZTEST(serial, test_master_opens_a_port_that_is_not_there)
{
	const struct omnimodbus_client_settings reconnect = {.reconnect = true, .reply_ms = 300U};
	struct omnimodbus_client other = {0};
	uint8_t frame[OMNIMODBUS_RTU_FRAME_MAX];
	const size_t length = make_reply(frame, 4711U);
	uint16_t value = 0U;

	line_driver.configure_result = -EIO;
	zassert_equal(omnimodbus_serial_zephyr(&serial, line_uart, &line_settings), OMNIMODBUS_OK);
	zassert_equal(omnimodbus_client_open(&client, &serial.transport, NULL),
		      OMNIMODBUS_ERROR_SYSTEM);
	zassert_equal(serial.transport.system_error, EIO);

	/* With reconnect, the requests report it, and the port belongs to this client all the time. */
	zassert_equal(omnimodbus_client_open(&client, &serial.transport, &reconnect),
		      OMNIMODBUS_OK);
	zassert_equal(omnimodbus_read_holding_registers(&client, UNIT, 5U, 1U, &value),
		      OMNIMODBUS_ERROR_SYSTEM);
	line_driver.configure_result = 0;
	zassert_equal(omnimodbus_client_open(&other, &serial.transport, &reconnect),
		      OMNIMODBUS_ERROR_ARGUMENT);
	omnimodbus_client_close(&other);
	zassert_equal(ask(frame, length, PAUSE_US, 0, &value), OMNIMODBUS_OK);
	zassert_equal(value, 4711U);
}
