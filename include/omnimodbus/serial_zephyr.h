/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial line of a Modbus RTU master or slave on Zephyr, for omnimodbus_client_open() or
 * omnimodbus_server_open(). It needs CONFIG_OMNIMODBUS_SERIAL and a UART driver with the
 * interrupt-driven API. Modbus has no login and no encryption, so everyone on the line can read and
 * change the data.
 */
#ifndef OMNIMODBUS_SERIAL_ZEPHYR_H_
#define OMNIMODBUS_SERIAL_ZEPHYR_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
#include <zephyr/net/socket_poll.h>
#endif

#include <omnimodbus/transport.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Whether the UART driver switches an RS-485 transceiver between sending and receiving. The names do
 * not say which line it is: RS-485 with a transceiver on GPIOs needs OMNIMODBUS_SERIAL_RS232.
 *
 * The wrong mode: if nobody switches the transceiver, requests end with OMNIMODBUS_ERROR_TIMEOUT. If
 * the driver refuses to switch, opening the port returns OMNIMODBUS_ERROR_NOT_SUPPORTED. */
enum omnimodbus_serial_mode {
	/* The driver does not switch: RS-232, or RS-485 with a transceiver that switches by itself or
	 * that the library switches with the GPIOs below. */
	OMNIMODBUS_SERIAL_RS232,
	/* The driver switches the direction (UART_CFG_FLOW_CTRL_RS485). Many drivers cannot do this. */
	OMNIMODBUS_SERIAL_RS485,
};

/* Initialise it with zeros and by member name: 0 always means the default. All devices on the line
 * need the same baud rate, parity and stop bits. There are always 8 data bits. */
struct omnimodbus_serial_settings {
	uint32_t baud;          /* 19200; any rate that the driver accepts */
	enum omnimodbus_parity parity; /* even */
	uint8_t stop_bits;      /* 1 or 2: 1. Without parity, the specification asks for 2 */
	enum omnimodbus_serial_mode mode;

	/* The pins of an RS-485 transceiver, for example from GPIO_DT_SPEC_GET(); without a port, there
	 * is no such pin. Only for OMNIMODBUS_SERIAL_RS232. The driver enable (DE) is active while the
	 * port sends, and the receiver enable (RE) while it does not. RE of most transceivers needs
	 * GPIO_ACTIVE_LOW in the devicetree. The pins are set in interrupts, so a GPIO expander on I2C
	 * or SPI does not work.
	 *
	 * The port stops sending when uart_irq_tx_complete() of the driver says that all has left. If
	 * a driver says so too early, the last character is cut. For a driver without this function,
	 * the library waits two characters more than the frame should take. */
	struct gpio_dt_spec driver_enable;
	struct gpio_dt_spec receiver_enable;

	/* The silence that ends a frame: 3.5 characters, or 1750 above 19200 baud (MSL 2.5.1.1). A
	 * shorter time has no effect. The library rounds up to a tick of the kernel and adds one, so
	 * choose CONFIG_SYS_CLOCK_TICKS_PER_SEC of 2000 or more. */
	uint32_t silence_us;
	/* The longest delay that the UART adds inside a frame: none. A UART that interrupts only after
	 * several characters needs the time of those. After such a pause, a request or reply that is
	 * not complete is damaged. A time that is shorter than the silence has no effect. */
	uint32_t piece_gap_ms;
	/* The line returns the sent bytes, as some RS-485 circuits do. Client and server then compare
	 * and drop them. Not together with receiver_enable, which prevents the echo.
	 *
	 * If this does not fit the line, requests of a master fail with OMNIMODBUS_ERROR_LINE, or
	 * with OMNIMODBUS_ERROR_TIMEOUT for codes 5 and 6; without it, an echo can pass for the
	 * reply to these two. A slave with this on a line without echo can drop a request that
	 * follows its reply at once. Without this on a line with echo, a slave takes its own reply
	 * to code 5, 6 or 22 for a new request, and writes and replies again for ever. */
	bool local_echo;
};

/* The object must stay in place while a client or server uses it; best make it static. On a chip with
 * several cores, an interrupt that began before the port was closed can still read it for a moment
 * after that, so do not free it or prepare it again at once. The members except transport are
 * private. */
struct omnimodbus_serial {
	struct omnimodbus_transport transport;
	const struct device *uart;
	struct uart_config line;
	struct gpio_dt_spec driver_enable;
	struct gpio_dt_spec receiver_enable;
	uint8_t wanted; /* what wait() waits for */

	/* Of the thread and the interrupts, under the lock. */
	bool open;
	bool failed;  /* the UART does not send */
	bool quiet;   /* the silence after the last byte is over */
	bool damaged; /* a damaged byte came behind the first clean ones of the ring */
	bool can_ask; /* the driver tells whether everything has left */
	uint8_t errors; /* what the driver reported last */
	uint8_t sending;
	uint16_t first; /* in the ring */
	uint16_t count;
	uint16_t clean;
	uint16_t frame_length;
	uint16_t filled; /* what the UART has of the frame */
	uint16_t room;   /* characters that it took first, when it was empty */
	atomic_t enabling; /* a call that enables the transmit interrupt has not returned */
	const uint8_t *frame;
	uint64_t last_byte_us;
	uint64_t send_end_us; /* when the last sent bit has left, by calculation */
	struct k_timer timer; /* the silence, or the end of the frame that is sent */
	struct k_sem changed;
#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
	struct k_work work;
	int event;
#endif
	uint8_t ring[CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE];
	struct k_spinlock lock;
};

/* Prepares a UART, for example DEVICE_DT_GET(DT_NODELABEL(uart1)). The console and other parts of the
 * program must not use it. omnimodbus_client_open() for a master, or omnimodbus_server_open() for a
 * slave, opens it and reports a failure:
 *
 * OMNIMODBUS_ERROR_SYSTEM: see serial->transport.system_error, for example ENODEV when the UART or the
 *     GPIO is not ready.
 * OMNIMODBUS_ERROR_NOT_SUPPORTED: the driver does not accept the settings, or has no interrupt-driven
 *     API.
 *
 * A driver without uart_configure(), or a program without CONFIG_UART_USE_RUNTIME_CONFIGURE, leaves
 * the line as the devicetree sets it. If the driver tells the settings, they must be equal to those
 * given here. If it does not, nothing checks them, so give the same: the library takes the silence
 * from them. OMNIMODBUS_SERIAL_RS485 is then not supported.
 *
 * The driver tells the library about parity, framing and overrun errors with uart_err_check(). Only the
 * checksum protects a frame if the driver has no such function, or without
 * CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK, which is off for drivers that lose bytes in it (Kinetis UART,
 * Renesas RA SAU). A frame whose only fault is a parity bit is then accepted. Many drivers never clear
 * an error that they have reported, so one that is reported again without a break counts only once.
 * With every driver, a repeated error can therefore go unnoticed, and the checksum protects the frame.
 *
 * No call waits for the line, with one exception: the drivers of the PL011 and of Ambiq call the
 * library in a loop when it begins to send. If their FIFO lasts less than two ticks of the kernel, the
 * step that sends waits until the UART has taken the whole frame, or until the time limit below. More
 * urgent threads and interrupts still run during this wait. With local_echo, the thread cannot take the
 * echo meanwhile, so one that is longer than CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE is lost in part and
 * counts as damaged; the default is enough for any echo. A higher CONFIG_SYS_CLOCK_TICKS_PER_SEC
 * avoids the wait.
 *
 * If the UART does not send, the library releases the line at the latest 20 ms or 10 characters after
 * the calculated end of the frame, and the request or the server ends with OMNIMODBUS_ERROR_SYSTEM
 * and EIO.
 *
 * While the program does not step the client or server, the port holds
 * CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE bytes. Those that come after that are lost, and the frame they
 * belong to counts as damaged.
 *
 * uart and serial must stay in place as long as a client or server uses them; the settings are
 * copied, and may be NULL for the defaults.
 *
 * Returns OMNIMODBUS_OK or OMNIMODBUS_ERROR_ARGUMENT; after that, omnimodbus_client_open() and
 * omnimodbus_server_open() refuse the object. Nothing has to be freed: omnimodbus_client_close() or
 * omnimodbus_server_close() closes the port. Do not call this function for an object that a client or
 * server uses. */
enum omnimodbus_result omnimodbus_serial_zephyr(struct omnimodbus_serial *serial,
						const struct device *uart,
						const struct omnimodbus_serial_settings *settings);

#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
/* For an own event loop: fills the entry of zsock_poll() with what the port waits for now, and returns
 * the number of entries, 0 or 1. If that is more than size, nothing is filled. Call it again after
 * each step. Each open port uses one of CONFIG_ZVFS_EVENTFD_MAX, and one of CONFIG_ZVFS_POLL_MAX in
 * the call. The entry becomes ready through the system work queue, so a work item that blocks this
 * queue delays the wake-up. */
size_t omnimodbus_serial_poll_entries(const struct omnimodbus_serial *serial,
				      struct zsock_pollfd *entries, size_t size);
#endif

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_SERIAL_ZEPHYR_H_ */
