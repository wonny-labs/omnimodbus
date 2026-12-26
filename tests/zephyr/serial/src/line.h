/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A UART with the time of a real line, for the tests: a driver whose handler runs in an interrupt, and
 * the far end of the line. One character at 10000 baud with parity takes 1100 us, which is a whole
 * number of ticks.
 */
#ifndef LINE_H_
#define LINE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/drivers/uart.h>

#define LINE_BAUD         10000U
#define LINE_CHARACTER_US 1100U
#define LINE_HISTORY      600U

/* What the driver does; line_reset() sets it to that of a good driver. */
struct line_driver {
	size_t fifo;            /* characters that the transmitter takes at once */
	bool can_configure;     /* has uart_configure() */
	bool can_tell_settings; /* has uart_config_get() */
	bool can_check_errors;  /* has uart_err_check() */
	bool can_complete;      /* has uart_irq_tx_complete() */
	int configure_result;
	uint32_t busy_us;       /* reports for so long after the last character that it still sends */
	bool stuck;             /* sends nothing */
	bool no_send_interrupt;
	bool calls_at_once;     /* uart_irq_tx_enable() calls the handler itself, as some drivers do */
	/* uart_irq_tx_enable() calls the handler until that disables the interrupt, as the drivers of
	 * the PL011 and of Ambiq do. Its interrupt also comes only at an eighth of the FIFO. */
	bool calls_until_disabled;
	/* uart_err_check() reads the data register, as the driver of the Kinetis UART does: what waits
	 * in the receiver is lost. */
	bool check_takes_bytes;
	bool keeps_errors;      /* uart_err_check() does not clear what it reports */
	bool errors_of_last;    /* it reports only the errors of the byte that was read last */
	bool read_clears_errors; /* it reports nothing after the byte is read */
	/* The transmitter is so fast that a character is shorter than a tick. The clock then tells what
	 * has left, and line_sent does not work. The FIFO holds any echo. */
	uint32_t fast_character_us;
	uint32_t late_us;       /* before the first interrupt of a frame, another one runs so long */
	uint32_t begin_us;      /* the first interrupt of a frame comes so long after it is on */
	uint32_t gap_us;        /* the interrupt after each character comes so late */
	void (*before_enable)(void); /* called when a thread enables the transmit interrupt */
	void (*after_first_call)(void); /* with calls_until_disabled: after the first of these */
	struct uart_config settings;
};

/* One character that the UART sent. */
struct line_sent {
	uint8_t byte;
	uint64_t start_us;
	uint64_t end_us;
	/* The enable pins as levels of the transceiver, at the start and at the end. */
	bool driver_on;
	bool receiver_on;
};

extern const struct device *const line_uart;
extern struct line_driver line_driver;
extern struct line_sent line_sent[LINE_HISTORY];
extern volatile size_t line_sent_count;

void line_reset(void);
/* The far end sends these bytes one after the other, behind those that it sends already. pause_us
 * comes before the first, and errors with the last. */
void line_put(const uint8_t *bytes, size_t length, uint32_t pause_us, int errors);
/* Waits until the far end has sent all. */
void line_flush(void);
/* When the last character of the far end was there. */
uint64_t line_put_end_us(void);
/* Everything that the UART sends comes back. */
void line_echo(bool on);
/* The clock in cycles when the last character of a fast transmitter has left, and whether the line was
 * silent inside the frame. */
uint32_t line_fast_end(void);
bool line_fast_gap(void);
/* Both interrupts are off, and there is no handler. */
bool line_is_released(void);

#endif /* LINE_H_ */
