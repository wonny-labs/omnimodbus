/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 */
#include "line.h"
#include <string.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#define FIFO_MAX 16U
/* More calls of the handler than this in one interrupt mean that it would never end. */
#define CALLS_MAX 1000U
#define CALL_US   10U /* the time of one call, if a thread waits in a loop of them */

struct arrival {
	uint8_t byte;
	uint8_t errors;
	uint32_t after_us; /* the time from the last character to the end of this one */
};

static const struct gpio_dt_spec driver_enable =
	GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), driver_enable_gpios);
static const struct gpio_dt_spec receiver_enable =
	GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), receiver_enable_gpios);

struct line_driver line_driver;
struct line_sent line_sent[LINE_HISTORY];
volatile size_t line_sent_count;

static uart_irq_callback_user_data_t handler;
static void *handler_data;
static bool receive_on;
static bool send_on;
static bool echo;
static volatile unsigned int in_handler; /* an interrupt can come inside a call from a thread */
static bool first_call; /* the driver calls the handler itself when the interrupt is enabled */

static struct arrival arrivals[LINE_HISTORY];
static size_t arrival_first;
static size_t arrival_count;
static uint64_t arrival_end_us;

static uint8_t receive_fifo[FIFO_MAX];
static uint8_t receive_errors[FIFO_MAX]; /* of each byte */
static size_t received;
static int errors;

static uint8_t send_fifo[FIFO_MAX];
static size_t unsent; /* with the character that is on the line */
static uint64_t send_end_us;
static uint32_t fast_end;
static bool fast_begun;
static bool fast_gap;
static uint8_t fast_bytes[LINE_HISTORY]; /* of the last frame, for its echo */
static size_t fast_count;
static size_t fast_read;

static struct k_timer arrive_timer;
static struct k_timer leave_timer;
static struct k_timer interrupt_timer;

static uint64_t now_us(void)
{
	return k_ticks_to_us_floor64((uint64_t)k_uptime_ticks());
}

/* A relative time gets a tick more when it does not start in a timer. */
static void start_timer(struct k_timer *timer, uint32_t after_us)
{
	k_timer_start(timer,
		      K_TIMEOUT_ABS_TICKS(k_uptime_ticks() + k_us_to_ticks_near32(after_us)),
		      K_NO_WAIT);
}

/* The characters in a fast transmitter. */
static size_t fast_unsent(void)
{
	const int32_t left = (int32_t)(fast_end - k_cycle_get_32());

	return !fast_begun || left <= 0
		       ? 0U
		       : k_cyc_to_us_ceil32((uint32_t)left) / line_driver.fast_character_us + 1U;
}

static size_t send_room(void)
{
	const size_t used = line_driver.fast_character_us != 0U ? fast_unsent() : unsent;

	return used < line_driver.fifo ? line_driver.fifo - used : 0U;
}

static bool wants_bytes(void)
{
	return send_on && send_room() >= (line_driver.calls_until_disabled
						  ? line_driver.fifo - line_driver.fifo / 8U
						  : 1U);
}

/* The bytes that wait in the receiver. */
static size_t waiting(void)
{
	return line_driver.fast_character_us != 0U && echo ? fast_count - fast_unsent() - fast_read
							  : received;
}

static bool wants_interrupt(void)
{
	return (receive_on && waiting() > 0U) || (!line_driver.no_send_interrupt && wants_bytes());
}

static void call_handler(void)
{
	in_handler++;
	handler(line_uart, handler_data);
	in_handler--;
}

/* The interrupt of a UART stays pending as long as its cause. */
static void interrupt(void)
{
	unsigned int calls = 0U;

	while (handler != NULL && wants_interrupt()) {
		call_handler();
		calls++;
		zassert_true(calls < CALLS_MAX, "the interrupt never ends");
	}
}

static void interrupt_later(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	k_busy_wait(line_driver.late_us);
	interrupt();
	if (echo && fast_read < fast_count && handler != NULL) {
		k_timer_start(&interrupt_timer, K_TICKS(1), K_NO_WAIT);
	}
}

static bool pin_is_active(const struct gpio_dt_spec *pin)
{
	return gpio_emul_output_get(pin->port, pin->pin) !=
	       ((pin->dt_flags & GPIO_ACTIVE_LOW) != 0 ? 1 : 0);
}

static void begin_character(void)
{
	zassert_true(line_sent_count < LINE_HISTORY);
	line_sent[line_sent_count] = (struct line_sent){
		.byte = send_fifo[0],
		.start_us = now_us(),
		.driver_on = pin_is_active(&driver_enable),
		.receiver_on = pin_is_active(&receiver_enable),
	};
	start_timer(&leave_timer, LINE_CHARACTER_US);
}

static void take_in(uint8_t byte, int new_errors)
{
	if (!line_driver.errors_of_last) {
		errors |= new_errors;
	}
	if (received < FIFO_MAX) {
		receive_fifo[received] = byte;
		receive_errors[received] = (uint8_t)new_errors;
		received++;
	} else {
		errors |= UART_ERROR_OVERRUN;
	}
}

static void leave(struct k_timer *timer)
{
	struct line_sent *sent = &line_sent[line_sent_count];

	ARG_UNUSED(timer);
	sent->end_us = now_us();
	sent->driver_on = sent->driver_on && pin_is_active(&driver_enable);
	sent->receiver_on = sent->receiver_on || pin_is_active(&receiver_enable);
	line_sent_count++;
	if (echo) {
		take_in(sent->byte, 0);
	}
	unsent--;
	memmove(send_fifo, &send_fifo[1], unsent);
	send_end_us = now_us();
	if (unsent > 0U) {
		begin_character();
	}
	if (line_driver.gap_us > 0U) {
		start_timer(&interrupt_timer, line_driver.gap_us);
	} else {
		interrupt();
	}
}

static void arrive(struct k_timer *timer)
{
	const struct arrival arrival = arrivals[arrival_first];

	ARG_UNUSED(timer);
	arrival_first++;
	arrival_end_us = now_us();
	if (arrival_first < arrival_count) {
		start_timer(&arrive_timer, arrivals[arrival_first].after_us);
	}
	take_in(arrival.byte, arrival.errors);
	interrupt();
}

void line_put(const uint8_t *bytes, size_t length, uint32_t pause_us, int new_errors)
{
	unsigned int key = irq_lock();
	const bool idle = arrival_first == arrival_count;

	if (idle) {
		arrival_first = 0U;
		arrival_count = 0U;
	}
	zassert_true(length > 0U && arrival_count + length <= LINE_HISTORY);
	for (size_t i = 0U; i < length; i++) {
		arrivals[arrival_count + i] = (struct arrival){
			.byte = bytes[i],
			.errors = (uint8_t)(i + 1U == length ? new_errors : 0),
			.after_us = LINE_CHARACTER_US + (i == 0U ? pause_us : 0U),
		};
	}
	arrival_count += length;
	if (idle) {
		start_timer(&arrive_timer, arrivals[0].after_us);
	}
	irq_unlock(key);
}

void line_flush(void)
{
	while (arrival_first < arrival_count) {
		k_usleep(100);
	}
}

uint64_t line_put_end_us(void)
{
	return arrival_end_us;
}

void line_echo(bool on)
{
	echo = on;
}

bool line_is_released(void)
{
	return handler == NULL && !receive_on && !send_on;
}

void line_reset(void)
{
	k_timer_stop(&arrive_timer);
	k_timer_stop(&leave_timer);
	k_timer_stop(&interrupt_timer);
	handler = NULL;
	receive_on = false;
	send_on = false;
	echo = false;
	arrival_first = 0U;
	arrival_count = 0U;
	received = 0U;
	errors = 0;
	unsent = 0U;
	send_end_us = 0U;
	fast_begun = false;
	fast_gap = false;
	fast_count = 0U;
	fast_read = 0U;
	in_handler = 0U;
	first_call = true;
	line_sent_count = 0U;
	line_driver = (struct line_driver){.fifo = FIFO_MAX,
					   .can_configure = true,
					   .can_tell_settings = true,
					   .can_check_errors = true,
					   .can_complete = true,
					   .check_takes_bytes = !IS_ENABLED(
						   CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK)};
}

uint32_t line_fast_end(void)
{
	return fast_end;
}

bool line_fast_gap(void)
{
	return fast_gap;
}

/* The driver */

static int line_err_check(const struct device *dev)
{
	const int found = errors;

	ARG_UNUSED(dev);
	if (!line_driver.can_check_errors) {
		return -ENOSYS;
	}
	if (line_driver.check_takes_bytes) {
		received = 0U;
	}
	if (!line_driver.keeps_errors) {
		errors = 0;
	}
	return found;
}

static int line_configure(const struct device *dev, const struct uart_config *settings)
{
	ARG_UNUSED(dev);
	if (!line_driver.can_configure) {
		return -ENOSYS;
	}
	if (line_driver.configure_result == 0) {
		line_driver.settings = *settings;
	}
	return line_driver.configure_result;
}

static int line_config_get(const struct device *dev, struct uart_config *settings)
{
	ARG_UNUSED(dev);
	if (!line_driver.can_tell_settings) {
		return -ENOSYS;
	}
	*settings = line_driver.settings;
	return 0;
}

static void check_in_handler(void)
{
	zassert_true(in_handler > 0U, "allowed only in the interrupt handler");
}

static void fill_fast(size_t count)
{
	if (fast_unsent() == 0U) {
		fast_gap = fast_gap || fast_begun;
		fast_end = k_cycle_get_32();
	}
	fast_begun = true;
	fast_end += line_driver.stuck
			    ? k_us_to_cyc_ceil32(1000000U)
			    : k_us_to_cyc_ceil32(count * line_driver.fast_character_us);
}

static int line_fifo_fill(const struct device *dev, const uint8_t *bytes, int length)
{
	const size_t room = send_room(); /* once, because the time goes on */
	const size_t taken = MIN((size_t)length, room);

	ARG_UNUSED(dev);
	check_in_handler();
	if (line_driver.fast_character_us != 0U) {
		if (taken > 0U) {
			memcpy(&fast_bytes[fast_count], bytes, taken);
			fast_count += taken;
			fill_fast(taken);
		}
		return (int)taken;
	}
	memcpy(&send_fifo[unsent], bytes, taken);
	unsent += taken;
	if (unsent == taken && taken > 0U && !line_driver.stuck) {
		begin_character();
	}
	return (int)taken;
}

static int line_fifo_read(const struct device *dev, uint8_t *bytes, const int size)
{
	const size_t count = waiting(); /* once, because the time goes on */
	const size_t taken = MIN((size_t)size, count);

	ARG_UNUSED(dev);
	check_in_handler();
	if (line_driver.fast_character_us != 0U) {
		memcpy(bytes, &fast_bytes[fast_read], taken);
		fast_read += taken;
		return (int)taken;
	}
	memcpy(bytes, receive_fifo, taken);
	if (taken > 0U && line_driver.errors_of_last) {
		errors = receive_errors[taken - 1U];
	} else if (taken > 0U && line_driver.read_clears_errors) {
		errors = 0;
	}
	received -= taken;
	memmove(receive_fifo, &receive_fifo[taken], received);
	memmove(receive_errors, &receive_errors[taken], received);
	return (int)taken;
}

static void line_tx_enable(const struct device *dev)
{
	ARG_UNUSED(dev);
	if (line_driver.before_enable != NULL && !k_is_in_isr()) {
		line_driver.before_enable();
	}
	if (!k_is_in_isr()) {
		fast_begun = false; /* a new frame */
		fast_count = 0U;
		fast_read = 0U;
	}
	send_on = true;
	if (line_driver.fast_character_us != 0U && echo) {
		k_timer_start(&interrupt_timer, K_TICKS(1), K_NO_WAIT);
	}
	if (line_driver.calls_until_disabled) {
		unsigned int calls = 0U;

		if (!first_call) {
			return;
		}
		first_call = false;
		while (send_on) {
			call_handler();
			k_busy_wait(CALL_US);
			calls++;
			if (calls == 1U && line_driver.after_first_call != NULL &&
			    !k_is_in_isr()) {
				line_driver.after_first_call();
			}
			zassert_true(!k_is_in_isr() || calls < CALLS_MAX,
				     "the interrupt never ends");
		}
	} else if (line_driver.calls_at_once) {
		interrupt();
	} else if (line_driver.begin_us > 0U && !k_is_in_isr()) {
		start_timer(&interrupt_timer, line_driver.begin_us);
	} else {
		k_timer_start(&interrupt_timer, K_NO_WAIT, K_NO_WAIT);
	}
}

static void line_tx_disable(const struct device *dev)
{
	ARG_UNUSED(dev);
	send_on = false;
	first_call = true;
}

static int line_tx_ready(const struct device *dev)
{
	ARG_UNUSED(dev);
	check_in_handler();
	return wants_bytes() ? (int)send_room() : 0;
}

static int line_tx_complete(const struct device *dev)
{
	ARG_UNUSED(dev);
	check_in_handler();
	if (!line_driver.can_complete) {
		return -ENOSYS;
	}
	return unsent == 0U && now_us() >= send_end_us + line_driver.busy_us;
}

static void line_rx_enable(const struct device *dev)
{
	ARG_UNUSED(dev);
	receive_on = true;
	k_timer_start(&interrupt_timer, K_NO_WAIT, K_NO_WAIT);
}

static void line_rx_disable(const struct device *dev)
{
	ARG_UNUSED(dev);
	receive_on = false;
}

static int line_rx_ready(const struct device *dev)
{
	ARG_UNUSED(dev);
	check_in_handler();
	return waiting() > 0U;
}

static int line_is_pending(const struct device *dev)
{
	ARG_UNUSED(dev);
	return wants_interrupt();
}

static void line_update(const struct device *dev)
{
	ARG_UNUSED(dev);
}

static void line_callback_set(const struct device *dev, uart_irq_callback_user_data_t callback,
			      void *data)
{
	ARG_UNUSED(dev);
	handler = callback;
	handler_data = data;
}

static int line_init(const struct device *dev)
{
	ARG_UNUSED(dev);
	k_timer_init(&arrive_timer, arrive, NULL);
	k_timer_init(&leave_timer, leave, NULL);
	k_timer_init(&interrupt_timer, interrupt_later, NULL);
	return 0;
}

static DEVICE_API(uart, line_api) = {
	.err_check = line_err_check,
	.configure = line_configure,
	.config_get = line_config_get,
	.fifo_fill = line_fifo_fill,
	.fifo_read = line_fifo_read,
	.irq_tx_enable = line_tx_enable,
	.irq_tx_disable = line_tx_disable,
	.irq_tx_ready = line_tx_ready,
	.irq_rx_enable = line_rx_enable,
	.irq_rx_disable = line_rx_disable,
	.irq_tx_complete = line_tx_complete,
	.irq_rx_ready = line_rx_ready,
	.irq_is_pending = line_is_pending,
	.irq_update = line_update,
	.irq_callback_set = line_callback_set,
};

DEVICE_DEFINE(line, "line", line_init, NULL, NULL, NULL, POST_KERNEL, 50, &line_api);

const struct device *const line_uart = DEVICE_GET(line);
