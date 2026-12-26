/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial transport on the interrupt-driven UART API of Zephyr; the header states the contract.
 *
 * The interrupt handler of the UART puts received bytes into the ring and takes the bytes to send
 * directly from the caller's frame. One timer is enough, because a serial line only receives or only
 * sends: it ends at the silence after the last byte, or when the frame should have left. The thread,
 * the handler and the timer share the object under its lock.
 *
 * uart_irq_tx_enable() and uart_irq_rx_enable() are called without the lock, because some drivers call
 * the handler inside them, and others can wait there for the power of the UART. The drivers of the
 * PL011 and of Ambiq even call it until it disables the interrupt. For them, the handler does so after
 * each part of the frame, and the timer enables the interrupt again.
 */
#include "system_clock.h"
#include <omnimodbus/serial_zephyr.h>

#include <errno.h>
#include <string.h>

#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
#include <zephyr/net/socket.h>
#include <zephyr/sys/fdtable.h>
#include <zephyr/zvfs/eventfd.h>
#endif

#define DEFAULT_BAUD      19200U
#define FIXED_SILENCE_US  1750U /* above 19200 baud (MSL 2.5.1.1) */
#define FIXED_ABOVE_BAUD  19200U
/* The thread is woken when so many bytes wait. */
#define HALF_FULL         (CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE / 2U)
/* How long after the calculated end the UART may still send: the longer of the two. The second is for
 * drivers that look at the UART only now and then, as those of Zephyr's simulator. */
#define LATE_CHARACTERS   10U
#define LATE_US           20000U
/* The time of the kernel can be a tick old. */
#define TICK_US           k_ticks_to_us_ceil32(1U)
/* Without uart_irq_tx_complete(): characters that can still be in the UART at the calculated end. */
#define UNKNOWN_CHARACTERS 2U
#define DAMAGE (UART_ERROR_OVERRUN | UART_ERROR_PARITY | UART_ERROR_FRAMING | UART_BREAK)

enum sending {
	NOT_SENDING,
	STARTING,  /* the handler has not been called for the frame yet */
	FILLING,   /* the UART does not have the whole frame yet */
	REFILLING, /* the same, but the driver calls the handler in a loop, and the timer refills */
	DRAINING,  /* it has; the timer runs to the end of the frame */
	ASKING,    /* the transmit interrupt is on, so that the handler asks whether all has left */
};

static uint32_t divide_up(uint32_t dividend, uint32_t divisor)
{
	return dividend / divisor + (dividend % divisor != 0U ? 1U : 0U);
}

static uint32_t larger(uint32_t a, uint32_t b)
{
	return a > b ? a : b;
}

static enum omnimodbus_result system_error(struct omnimodbus_serial *serial, int error)
{
	serial->transport.system_error = error;
	return OMNIMODBUS_ERROR_SYSTEM;
}

/* For a call that sets up the port: whether the driver does not have it, or something else failed. */
static enum omnimodbus_result setup_error(struct omnimodbus_serial *serial, int error)
{
	if (error == -EINVAL || error == -ENOSYS || error == -ENOTSUP) {
		return OMNIMODBUS_ERROR_NOT_SUPPORTED;
	}
	return system_error(serial, -error);
}

/* Under the lock, or for a port that is closed: the thread, the handler and the timer */

/* Fires at until_us or up to a tick later. The time of the kernel is only exact to a tick, so whoever
 * needs a time that is over for sure adds TICK_US to it. */
static void start_timer(struct omnimodbus_serial *serial, uint64_t until_us)
{
	const uint64_t time_us = system_now_us(NULL);
	const uint64_t ticks = until_us > time_us ? k_us_to_ticks_ceil64(until_us - time_us) : 1U;

	k_timer_start(&serial->timer, K_TICKS((k_ticks_t)ticks), K_NO_WAIT);
}

static void begin_silence(struct omnimodbus_serial *serial)
{
	/* silence_us has a tick more than the silence, and the kernel adds it again, except in an
	 * interrupt that comes inside its own one. The thread then wakes too early, which is allowed:
	 * the client and the server look at the time themselves. */
	k_timer_start(&serial->timer, K_TICKS(k_us_to_ticks_ceil32(serial->transport.silence_us) - 1U),
		      K_NO_WAIT);
}

static void wake(struct omnimodbus_serial *serial)
{
	k_sem_give(&serial->changed);
#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
	(void)k_work_submit(&serial->work);
#endif
}

/* Whether the thread has something to do. Bytes count when the line is silent, or the ring half
 * full, because waking it for every byte would cost much time. */
static bool is_ready(const struct omnimodbus_serial *serial)
{
	const bool receive = (serial->count > 0U || serial->damaged) &&
			     (serial->quiet || serial->count >= HALF_FULL);

	if (!serial->open || serial->wanted == 0U) {
		return false;
	}
	return serial->failed || ((serial->wanted & OMNIMODBUS_WANT_RECEIVE) != 0U && receive) ||
	       ((serial->wanted & OMNIMODBUS_WANT_SEND) != 0U && serial->sending == NOT_SENDING);
}

static void switch_pin(const struct gpio_dt_spec *pin, int value)
{
	if (pin->port != NULL) {
		(void)gpio_pin_set_dt(pin, value);
	}
}

/* The transceiver receives. */
static void release_line(const struct omnimodbus_serial *serial)
{
	switch_pin(&serial->driver_enable, 0);
	switch_pin(&serial->receiver_enable, 1);
}

static void end_sending(struct omnimodbus_serial *serial, bool failed)
{
	uart_irq_tx_disable(serial->uart);
	k_timer_stop(&serial->timer);
	release_line(serial);
	serial->sending = NOT_SENDING;
	serial->failed = failed;
	if (!serial->quiet) {
		/* Bytes came in the meantime, such as an echo. */
		begin_silence(serial);
	}
	wake(serial);
}

static bool is_late(const struct omnimodbus_serial *serial)
{
	const uint32_t late_us =
		larger(LATE_CHARACTERS * serial->transport.character_us, LATE_US);

	return system_now_us(NULL) >= serial->send_end_us + late_us;
}

static void ask_later(struct omnimodbus_serial *serial)
{
	start_timer(serial, system_now_us(NULL) + serial->transport.character_us);
}

/* The interrupt handler of the UART */

/* Whether the driver reports an error that it did not report at the last call. Many drivers never clear
 * the flags, and one error would damage every later frame. */
static bool has_new_error(struct omnimodbus_serial *serial)
{
#ifdef CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK
	const int found = uart_err_check(serial->uart);
	const unsigned int errors = found > 0 ? (unsigned int)found & DAMAGE : 0U;
	const bool has_new = (errors & ~(unsigned int)serial->errors) != 0U;

	serial->errors = (uint8_t)errors;
	return has_new;
#else
	ARG_UNUSED(serial);
	return false;
#endif
}

static void mark_damaged(struct omnimodbus_serial *serial)
{
	if (!serial->damaged) {
		serial->damaged = true;
		serial->clean = serial->count;
	}
}

static void store(struct omnimodbus_serial *serial, uint8_t byte, bool damaged)
{
	if (damaged || serial->count == sizeof(serial->ring)) {
		mark_damaged(serial);
		return;
	}
	serial->ring[(serial->first + serial->count) % sizeof(serial->ring)] = byte;
	serial->count++;
}

/* Reads one byte at a time and asks for errors before and after it, because some drivers tell only the
 * errors of the last byte, and others lose the errors when a byte is read. */
static void take_received(struct omnimodbus_serial *serial)
{
	const struct device *uart = serial->uart;
	const bool receiver_is_off =
		serial->sending != NOT_SENDING && serial->receiver_enable.port != NULL;
	const uint16_t count = serial->count;
	bool damaged = has_new_error(serial);
	bool received = false;
	uint8_t byte;

	while (uart_irq_rx_ready(uart) > 0 && uart_fifo_read(uart, &byte, 1) > 0) {
		damaged = has_new_error(serial) || damaged;
		if (!receiver_is_off) {
			store(serial, byte, damaged);
			received = true;
		}
		damaged = false;
	}
	if (damaged && !receiver_is_off) {
		mark_damaged(serial);
		received = true;
	}
	if (!received) {
		return;
	}
	serial->last_byte_us = system_now_us(NULL);
	serial->quiet = false;
	if (serial->sending == NOT_SENDING) {
		begin_silence(serial);
	}
	if (count < HALF_FULL && serial->count >= HALF_FULL) {
		wake(serial);
	}
}

/* When so many characters have left for sure, if the first one begins now. */
static uint64_t end_after(const struct omnimodbus_serial *serial, uint32_t characters)
{
	return system_now_us(NULL) + TICK_US +
	       characters * (uint64_t)serial->transport.character_us;
}

/* The driver calls the handler in a loop, so this ends the call. The timer enables the interrupt again
 * when half of the characters in the UART have left. If they are too few for that, the loop goes on,
 * because a gap would break the frame. */
static void fill_later(struct omnimodbus_serial *serial)
{
	const uint32_t ticks =
		k_us_to_ticks_floor32(serial->room * serial->transport.character_us);

	if (ticks >= 2U) {
		uart_irq_tx_disable(serial->uart);
		/* The timer can fire a tick later. */
		k_timer_start(&serial->timer, K_TICKS(larger(ticks / 2U, 2U) - 1U), K_NO_WAIT);
	}
}

/* Whether uart_irq_tx_enable() calls the handler for the thread that sends. */
static bool is_called_by_thread(const struct omnimodbus_serial *serial)
{
	return !k_is_in_isr() && atomic_get(&serial->enabling) != 0;
}

static void fill(struct omnimodbus_serial *serial)
{
	const struct device *uart = serial->uart;
	const uint16_t filled = serial->filled;

	if (serial->sending == STARTING) {
		serial->sending = FILLING;
		serial->send_end_us = end_after(serial, serial->frame_length);
	} else if (filled > 0U && is_called_by_thread(serial)) {
		/* The second call inside uart_irq_tx_enable(). */
		serial->sending = REFILLING;
	}
	/* When the timer enables the interrupt, these drivers say that the UART is not ready, although
	 * a part of its FIFO is free. */
	if (uart_irq_tx_ready(uart) > 0 || serial->sending == REFILLING) {
		const int taken = uart_fifo_fill(uart, &serial->frame[filled],
						 serial->frame_length - filled);

		serial->filled += (uint16_t)(taken > 0 ? taken : 0);
		if (filled == 0U) {
			serial->room = serial->filled;
		}
	}
	if (serial->filled < serial->frame_length) {
		if (serial->sending == REFILLING) {
			fill_later(serial);
		}
		return;
	}
	/* Only here in the handler can the library see whether the driver has this function. */
	serial->can_ask = uart_irq_tx_complete(uart) >= 0;
	uart_irq_tx_disable(uart);
	if (filled > 0U) {
		/* The interrupt can have come late. One character more can still be on the line. */
		const uint64_t least_us = end_after(serial, serial->filled - filled + 1U);

		if (serial->send_end_us < least_us) {
			serial->send_end_us = least_us;
		}
	}
	if (!serial->can_ask) {
		serial->send_end_us += UNKNOWN_CHARACTERS * serial->transport.character_us;
	}
	serial->sending = DRAINING;
	start_timer(serial, serial->send_end_us);
}

static void ask(struct omnimodbus_serial *serial)
{
	if (uart_irq_tx_complete(serial->uart) > 0) {
		end_sending(serial, false);
	} else if (is_late(serial)) {
		end_sending(serial, true);
	} else {
		/* Otherwise this interrupt would come again at once. */
		uart_irq_tx_disable(serial->uart);
		serial->sending = DRAINING;
		ask_later(serial);
	}
}

static void handle_interrupt(const struct device *uart, void *user_data)
{
	struct omnimodbus_serial *serial = user_data;
	k_spinlock_key_t key = k_spin_lock(&serial->lock);

	if (serial->open) {
		uart_irq_update(uart);
		take_received(serial);
		if (serial->sending == FILLING || serial->sending == REFILLING ||
		    (serial->sending == STARTING &&
		     (uart_irq_tx_ready(uart) > 0 || is_called_by_thread(serial)))) {
			fill(serial);
		} else if (serial->sending == ASKING) {
			ask(serial);
		} else if (uart_irq_tx_ready(uart) > 0) {
			/* The thread enabled it after the whole frame was taken. */
			uart_irq_tx_disable(uart);
		}
	} else {
		/* close() is about to do this, but the interrupt would not let it. */
		uart_irq_rx_disable(uart);
		uart_irq_tx_disable(uart);
	}
	k_spin_unlock(&serial->lock, key);
}

/* The timer */

static void handle_timer(struct k_timer *timer)
{
	struct omnimodbus_serial *serial = CONTAINER_OF(timer, struct omnimodbus_serial, timer);
	k_spinlock_key_t key = k_spin_lock(&serial->lock);
	bool enable = false;

	if (!serial->open) {
		/* Nothing is left to do. */
	} else if (serial->sending == NOT_SENDING) {
		serial->quiet = true;
		wake(serial);
	} else if (serial->sending == DRAINING) {
		if (system_now_us(NULL) < serial->send_end_us) {
			start_timer(serial, serial->send_end_us);
		} else if (!serial->can_ask) {
			end_sending(serial, false);
		} else {
			serial->sending = ASKING;
			enable = true;
			ask_later(serial);
		}
	} else if (serial->sending == STARTING && atomic_get(&serial->enabling) != 0) {
		/* A more urgent thread runs before the interrupt is on. The time of the UART has not
		 * begun. */
		serial->send_end_us = end_after(serial, serial->frame_length);
		ask_later(serial);
	} else if (is_late(serial)) {
		/* The transmit interrupt does not come. */
		end_sending(serial, true);
	} else {
		enable = serial->sending == REFILLING;
		/* If the handler sets no other time, to see whether the UART is late. */
		ask_later(serial);
	}
	if (enable) {
		(void)atomic_set(&serial->enabling, 1);
	}
	k_spin_unlock(&serial->lock, key);
	if (enable) {
		uart_irq_tx_enable(serial->uart);
		(void)atomic_set(&serial->enabling, 0);
	}
}

#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
/* An event descriptor has a mutex, so an interrupt cannot write to it. */
static void handle_work(struct k_work *work)
{
	struct omnimodbus_serial *serial = CONTAINER_OF(work, struct omnimodbus_serial, work);

	/* close() waits for this function before it closes the descriptor. */
	(void)zvfs_eventfd_write(serial->event, 1U);
}
#endif

/* The thread */

static enum omnimodbus_result set_pin(struct omnimodbus_serial *serial,
				      const struct gpio_dt_spec *pin, gpio_flags_t flags)
{
	int error;

	if (pin->port == NULL) {
		return OMNIMODBUS_OK;
	}
	if (!gpio_is_ready_dt(pin)) {
		return system_error(serial, ENODEV);
	}
	error = gpio_pin_configure_dt(pin, flags);
	return error != 0 ? system_error(serial, -error) : OMNIMODBUS_OK;
}

static enum omnimodbus_result set_line(struct omnimodbus_serial *serial)
{
	const struct uart_config *line = &serial->line;
	struct uart_config found;
	int error = uart_configure(serial->uart, line);

	/* The second one also means that the driver refuses the settings. */
	if (error != -ENOSYS &&
	    (error != -ENOTSUP || IS_ENABLED(CONFIG_UART_USE_RUNTIME_CONFIGURE))) {
		return error != 0 ? setup_error(serial, error) : OMNIMODBUS_OK;
	}
	if (uart_config_get(serial->uart, &found) != 0) {
		/* The devicetree sets the line. RS-485 needs the driver, so it must be sure. */
		return line->flow_ctrl == UART_CFG_FLOW_CTRL_NONE ? OMNIMODBUS_OK
								  : OMNIMODBUS_ERROR_NOT_SUPPORTED;
	}
	return found.baudrate == line->baudrate && found.parity == line->parity &&
			       found.stop_bits == line->stop_bits &&
			       found.data_bits == line->data_bits &&
			       found.flow_ctrl == line->flow_ctrl
		       ? OMNIMODBUS_OK
		       : OMNIMODBUS_ERROR_NOT_SUPPORTED;
}

static enum omnimodbus_result set_up(struct omnimodbus_serial *serial)
{
	enum omnimodbus_result result;
	int error;

	if (!device_is_ready(serial->uart)) {
		return system_error(serial, ENODEV);
	}
	result = set_pin(serial, &serial->driver_enable, GPIO_OUTPUT_INACTIVE);
	if (result == OMNIMODBUS_OK) {
		result = set_pin(serial, &serial->receiver_enable, GPIO_OUTPUT_ACTIVE);
	}
	if (result == OMNIMODBUS_OK) {
		result = set_line(serial);
	}
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	uart_irq_rx_disable(serial->uart);
	uart_irq_tx_disable(serial->uart);
	error = uart_irq_callback_user_data_set(serial->uart, handle_interrupt, serial);
	return error != 0 ? setup_error(serial, error) : OMNIMODBUS_OK;
}

static enum omnimodbus_result serial_open(void *context)
{
	struct omnimodbus_serial *serial = context;
	enum omnimodbus_result result;

	if (serial->open) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	result = set_up(serial);
	if (result != OMNIMODBUS_OK) {
		return result;
	}
#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
	serial->event = zvfs_eventfd(0U, ZVFS_EFD_NONBLOCK);
	if (serial->event < 0) {
		(void)uart_irq_callback_user_data_set(serial->uart, NULL, NULL);
		return system_error(serial, errno);
	}
#endif
	serial->failed = false;
	serial->quiet = true;
	serial->damaged = false;
	serial->errors = 0U;
	serial->sending = NOT_SENDING;
	serial->first = 0U;
	serial->count = 0U;
	serial->open = true;
	uart_irq_rx_enable(serial->uart);
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result serial_receive(void *context, size_t channel, uint8_t *data,
					     size_t size, struct omnimodbus_received *received)
{
	struct omnimodbus_serial *serial = context;
	k_spinlock_key_t key;
	size_t count;
	bool failed;

	(void)channel;
#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
	{
		zvfs_eventfd_t events;

		/* Before the look at the ring, so that a byte that comes now wakes the thread again. */
		(void)zvfs_eventfd_read(serial->event, &events);
	}
#endif
	key = k_spin_lock(&serial->lock);
	failed = serial->failed;
	/* First the clean bytes, and then all others with the mark. */
	count = serial->damaged && serial->clean > 0U ? serial->clean : serial->count;
	count = count < size ? count : size;
	received->count = count;
	received->last_byte_us = serial->last_byte_us;
	received->damaged = serial->damaged && serial->clean == 0U;
	for (size_t i = 0U; i < count; i++) {
		data[i] = serial->ring[(serial->first + i) % sizeof(serial->ring)];
	}
	serial->first = (uint16_t)((serial->first + count) % sizeof(serial->ring));
	serial->count -= (uint16_t)count;
	if (received->damaged) {
		serial->damaged = serial->count > 0U;
	} else if (serial->damaged) {
		serial->clean -= (uint16_t)count;
	}
	k_spin_unlock(&serial->lock, key);
	return failed ? system_error(serial, EIO) : OMNIMODBUS_OK;
}

static enum omnimodbus_result serial_send(void *context, size_t channel, const uint8_t *data,
					  size_t length, size_t *count)
{
	struct omnimodbus_serial *serial = context;
	k_spinlock_key_t key = k_spin_lock(&serial->lock);
	const bool failed = serial->failed;
	const bool begins = !failed && serial->sending == NOT_SENDING;

	(void)channel;
	if (begins) {
		serial->frame = data;
		serial->frame_length = (uint16_t)length;
		serial->filled = 0U;
		serial->sending = STARTING;
		serial->send_end_us = end_after(serial, serial->frame_length);
		switch_pin(&serial->receiver_enable, 0);
		switch_pin(&serial->driver_enable, 1);
		/* In case the transmit interrupt does not come. */
		start_timer(serial, serial->send_end_us);
		(void)atomic_set(&serial->enabling, 1);
	}
	k_spin_unlock(&serial->lock, key);
	if (begins) {
		/* Without a lock of the scheduler, because some drivers wait in this call. */
		uart_irq_tx_enable(serial->uart);
		(void)atomic_set(&serial->enabling, 0);
	}
	*count = begins ? length : 0U;
	return failed ? system_error(serial, EIO) : OMNIMODBUS_OK;
}

static bool serial_sent(void *context, size_t channel)
{
	struct omnimodbus_serial *serial = context;
	k_spinlock_key_t key = k_spin_lock(&serial->lock);
	/* Also after a fault; the next call reports it. */
	const bool sent = serial->sending == NOT_SENDING;

	(void)channel;
	k_spin_unlock(&serial->lock, key);
	return sent;
}

static void serial_want(void *context, size_t channel, unsigned int events)
{
	struct omnimodbus_serial *serial = context;

	(void)channel;
	serial->wanted = (uint8_t)events;
#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
	{
		k_spinlock_key_t key = k_spin_lock(&serial->lock);

		/* What is there already gives no event any more. */
		if (is_ready(serial)) {
			(void)k_work_submit(&serial->work);
		}
		k_spin_unlock(&serial->lock, key);
	}
#endif
}

#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
size_t omnimodbus_serial_poll_entries(const struct omnimodbus_serial *serial,
				      struct zsock_pollfd *entries, size_t size)
{
	if (!serial->open || serial->wanted == 0U) {
		return 0U;
	}
	if (size > 0U) {
		entries[0] = (struct zsock_pollfd){.fd = serial->event, .events = ZSOCK_POLLIN};
	}
	return 1U;
}
#endif

/* The semaphore is exact to a tick, but zsock_poll() only to a millisecond. An old event ends the wait
 * early, which is allowed. */
static void serial_wait(void *context, uint64_t until_us)
{
	struct omnimodbus_serial *serial = context;
	const uint64_t time_us = system_now_us(NULL);
	k_timeout_t timeout = K_FOREVER;
	k_spinlock_key_t key;
	bool ready;

	if (until_us != OMNIMODBUS_NEVER) {
		const uint64_t ticks =
			until_us > time_us ? k_us_to_ticks_ceil64(until_us - time_us) : 0U;

		/* To return early is allowed. */
		timeout = K_TICKS((k_ticks_t)(ticks < INT32_MAX ? ticks : INT32_MAX));
	}
	key = k_spin_lock(&serial->lock);
	ready = is_ready(serial);
	k_spin_unlock(&serial->lock, key);
	if (!ready) {
		(void)k_sem_take(&serial->changed, timeout);
	}
}

static void serial_close(void *context, size_t channel)
{
	struct omnimodbus_serial *serial = context;
	k_spinlock_key_t key;

	(void)channel;
	if (!serial->open) {
		return;
	}
	key = k_spin_lock(&serial->lock);
	serial->open = false;
	k_spin_unlock(&serial->lock, key);
	while (atomic_get(&serial->enabling) != 0) {
		/* The timer is about to enable the transmit interrupt on another core. */
	}
	uart_irq_rx_disable(serial->uart);
	uart_irq_tx_disable(serial->uart);
	k_timer_stop(&serial->timer);
	release_line(serial);
	(void)uart_irq_callback_user_data_set(serial->uart, NULL, NULL);
#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
	{
		struct k_work_sync sync;

		(void)k_work_cancel_sync(&serial->work, &sync);
		(void)zvfs_close(serial->event);
	}
#endif
}

static const struct omnimodbus_transport_ops serial_ops = {
	.now_us = system_now_us,
	.open = serial_open,
	.receive = serial_receive,
	.send = serial_send,
	.sent = serial_sent,
	.want = serial_want,
	.wait = serial_wait,
	.close = serial_close,
};

static bool settings_are_valid(const struct omnimodbus_serial_settings *settings)
{
	const bool has_pins =
		settings->driver_enable.port != NULL || settings->receiver_enable.port != NULL;

	return settings->stop_bits <= 2U &&
	       (unsigned int)settings->parity <= OMNIMODBUS_PARITY_NONE &&
	       (unsigned int)settings->mode <= OMNIMODBUS_SERIAL_RS485 &&
	       /* So that a time still fits after it is rounded up to ticks. */
	       settings->silence_us <= UINT32_MAX / 2U &&
	       settings->piece_gap_ms <= UINT32_MAX / 2U / 1000U &&
	       !(has_pins && settings->mode == OMNIMODBUS_SERIAL_RS485) &&
	       !(settings->local_echo && settings->receiver_enable.port != NULL);
}

/* The time of the kernel goes in ticks, so the difference of two times can be nearly a tick longer
 * than what has passed. */
static uint32_t whole_ticks(uint32_t us)
{
	return k_ticks_to_us_floor32(k_us_to_ticks_ceil32(us) + 1U);
}

enum omnimodbus_result omnimodbus_serial_zephyr(struct omnimodbus_serial *serial,
						const struct device *uart,
						const struct omnimodbus_serial_settings *settings)
{
	static const struct omnimodbus_serial_settings defaults;
	struct omnimodbus_transport *transport;
	uint32_t baud;
	uint32_t bits;
	uint32_t silence_us;

	if (serial == NULL) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	memset(serial, 0, sizeof(*serial));
	if (settings == NULL) {
		settings = &defaults;
	}
	if (uart == NULL || !settings_are_valid(settings)) {
		return OMNIMODBUS_ERROR_ARGUMENT;
	}
	baud = settings->baud != 0U ? settings->baud : DEFAULT_BAUD;
	/* A start bit, 8 data bits, the parity bit and the stop bits. */
	bits = 9U + (settings->parity != OMNIMODBUS_PARITY_NONE ? 1U : 0U) +
	       (settings->stop_bits == 2U ? 2U : 1U);
	silence_us = larger(settings->silence_us, baud > FIXED_ABOVE_BAUD
							  ? FIXED_SILENCE_US
							  : divide_up(bits * 3500000U, baud));

	serial->uart = uart;
	serial->driver_enable = settings->driver_enable;
	serial->receiver_enable = settings->receiver_enable;
	serial->line = (struct uart_config){
		.baudrate = baud,
		.parity = settings->parity == OMNIMODBUS_PARITY_EVEN  ? UART_CFG_PARITY_EVEN
			  : settings->parity == OMNIMODBUS_PARITY_ODD ? UART_CFG_PARITY_ODD
								      : UART_CFG_PARITY_NONE,
		.stop_bits = settings->stop_bits == 2U ? UART_CFG_STOP_BITS_2
						       : UART_CFG_STOP_BITS_1,
		.data_bits = UART_CFG_DATA_BITS_8,
		.flow_ctrl = settings->mode == OMNIMODBUS_SERIAL_RS485 ? UART_CFG_FLOW_CTRL_RS485
								       : UART_CFG_FLOW_CTRL_NONE,
	};
	k_timer_init(&serial->timer, handle_timer, NULL);
	(void)k_sem_init(&serial->changed, 0U, 1U);
#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
	k_work_init(&serial->work, handle_work);
#endif

	transport = &serial->transport;
	transport->ops = &serial_ops;
	transport->context = serial;
	transport->framing = OMNIMODBUS_FRAMING_RTU;
	transport->channel_count = 1U;
	transport->knows_arrival = true;
	transport->character_us = divide_up(bits * 1000000U, baud);
	transport->silence_us = whole_ticks(silence_us);
	transport->piece_gap_us =
		larger(whole_ticks(settings->piece_gap_ms * 1000U), transport->silence_us);
	transport->local_echo = settings->local_echo;
	return OMNIMODBUS_OK;
}
