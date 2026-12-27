/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial line of a Modbus RTU master or slave on Zephyr, for omb_client_open() or
 * omb_server_open(). It needs CONFIG_OMNIMODBUS_SERIAL and a UART (universal asynchronous
 * receiver-transmitter) driver with the interrupt-driven API. Modbus has no login and no encryption,
 * so everyone on the line can read and change the data.
 *
 * Cited below: MSL is "MODBUS over Serial Line V1.02".
 */
#ifndef OMB_SERIAL_ZEPHYR_H_
#define OMB_SERIAL_ZEPHYR_H_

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

/* The mode in which the UART is used.
 *
 * The wrong choice: if nothing switches an RS-485 transceiver between sending and receiving,
 * requests end with OMB_ERROR_TIMEOUT. If the driver refuses its RS-485 mode, opening the port
 * returns OMB_ERROR_NOT_SUPPORTED. */
enum omb_serial_mode {
	/* The ordinary UART mode: RS-232, or an RS-485 transceiver that switches by itself. The
	 * library does not touch the direction, except that it drives the pins that driver_enable
	 * and receiver_enable below name. */
	OMB_SERIAL_NORMAL,
	/* The RS-485 mode of the UART driver (UART_CFG_FLOW_CTRL_RS485). Many drivers cannot do
	 * this. */
	OMB_SERIAL_RS485,
};

/* Initialise it with zeros and by member name: 0 always means the default. All devices on the line
 * need the same baud rate, parity and stop bits. There are always 8 data bits. */
struct omb_serial_settings {
	uint32_t baud;          /* 19200; any rate that the driver accepts */
	enum omb_parity parity; /* even */
	uint8_t stop_bits;      /* 1 or 2: 1. Without parity, the specification asks for 2 */
	enum omb_serial_mode mode; /* OMB_SERIAL_NORMAL */

	/* The GPIO (general-purpose input/output) pins of an RS-485 transceiver, for example from
	 * GPIO_DT_SPEC_GET(); without a port, there is no such pin. Only for
	 * OMB_SERIAL_NORMAL. The driver enable (DE) is active while the port sends, and the
	 * receiver enable (RE) while it does not. RE of most transceivers needs GPIO_ACTIVE_LOW in
	 * the devicetree. The pins are set in interrupts, so a GPIO expander on I2C or SPI does not
	 * work.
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
	 * If this does not fit the line, requests of a master fail with OMB_ERROR_LINE, or
	 * with OMB_ERROR_TIMEOUT for codes 5 and 6; without it, an echo can pass for the
	 * reply to these two. A slave with this on a line without echo can drop a request that
	 * follows its reply at once. Without this on a line with echo, a slave takes its own reply
	 * to code 5, 6 or 22 for a new request, and writes and replies again for ever. */
	bool local_echo;
};

/* Prepare it where it is used, and do not copy or move it after that: it has a pointer to itself,
 * and interrupts use it. Best make it static. On a chip with several cores, an interrupt that began
 * before the port was closed can still read it for a moment after that, so do not free it or
 * prepare it again at once. The members except transport are private. */
struct omb_serial {
	struct omb_transport transport;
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

/**
 * @brief Prepares a UART; omb_client_open() for a master, or omb_server_open() for a slave, opens
 * it.
 *
 * The console and other parts of the program must not use the UART.
 *
 * A driver without uart_configure(), or a program without CONFIG_UART_USE_RUNTIME_CONFIGURE, leaves
 * the line as the devicetree sets it. If the driver tells the settings, they must be equal to those
 * given here. If it does not, nothing checks them, so give the same: the library takes the silence
 * from them. OMB_SERIAL_RS485 is then not supported.
 *
 * The driver tells the library about parity, framing and overrun errors with uart_err_check(). Only
 * the checksum protects a frame if the driver has no such function, or without
 * CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK, which is off for drivers that lose bytes in it (Kinetis UART,
 * Renesas RA SAU). A frame whose only fault is a parity bit is then accepted. Many drivers never
 * clear an error that they have reported, so one that is reported again without a break counts only
 * once. With every driver, a repeated error can therefore go unnoticed, and the checksum protects
 * the frame.
 *
 * No call waits for the line, with one exception: the drivers of the PL011 and of Ambiq call the
 * library in a loop when it begins to send. If their FIFO (the send buffer of the UART) lasts less
 * than two ticks of the kernel, the step that sends waits until the UART has taken the whole frame,
 * or until the time limit below. More urgent threads and interrupts still run during this wait. With
 * local_echo, the thread cannot take the echo meanwhile, so one that is longer than
 * CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE is lost in part and counts as damaged; the default is enough
 * for any echo. A higher CONFIG_SYS_CLOCK_TICKS_PER_SEC avoids the wait.
 *
 * If the UART does not send, the library releases the line at the latest 20 ms or 10 characters after
 * the calculated end of the frame, and the request or the server ends with OMB_ERROR_SYSTEM and EIO.
 *
 * While the program does not step the client or server, the port holds
 * CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE bytes. Those that come after that are lost, and the frame they
 * belong to counts as damaged.
 *
 * Nothing has to be freed: omb_client_close() or omb_server_close() closes the port. Do not call this
 * function for an object that a client or server uses.
 *
 * @param serial    The object to prepare.
 * @param uart      For example DEVICE_DT_GET(DT_NODELABEL(uart1)). uart and serial must stay in place
 *                  as long as a client or server uses them.
 * @param settings  Copied; may be NULL for the defaults.
 * @return OMB_OK or OMB_ERROR_ARGUMENT; after that, omb_client_open() and omb_server_open() refuse
 * the object.
 *
 * The call that opens the port reports a failure:
 *
 * OMB_ERROR_SYSTEM: see serial->transport.system_error, for example ENODEV when the UART or the GPIO
 * is not ready.
 *
 * OMB_ERROR_NOT_SUPPORTED: the driver does not accept the settings, or has no interrupt-driven API.
 */
enum omb_result omb_serial_zephyr_init(struct omb_serial *serial,
				       const struct device *uart,
				       const struct omb_serial_settings *settings);

#ifdef CONFIG_OMNIMODBUS_SERIAL_POLL
/**
 * @brief For an own event loop: fills the entry of zsock_poll() with what the port waits for now.
 *
 * Call it again after each step. Each open port uses one of CONFIG_ZVFS_EVENTFD_MAX, and one of
 * CONFIG_ZVFS_POLL_MAX in the call. The entry becomes ready through the system work queue, so a work
 * item that blocks this queue delays the wake-up.
 *
 * @param serial   A prepared object.
 * @param entries  Gets the entry.
 * @param size     The number of entries that fit.
 * @return The number of entries, 0 or 1. If that is more than size, nothing is filled.
 */
size_t omb_serial_poll_entries(const struct omb_serial *serial,
			       struct zsock_pollfd *entries, size_t size);
#endif

#ifdef __cplusplus
}
#endif

#endif /* OMB_SERIAL_ZEPHYR_H_ */
