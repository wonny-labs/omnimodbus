/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: what the serial transports of every system calculate from their settings.
 */
#ifndef SERIAL_LINE_H_
#define SERIAL_LINE_H_

#include <stdbool.h>
#include <stdint.h>

#include <omnimodbus/transport.h>

struct serial_line {
	uint32_t baud;
	uint32_t character_us; /* rounded up */
	uint32_t silence_us;
	uint8_t stop_bits;
};

static inline uint32_t serial_line_larger(uint32_t a, uint32_t b)
{
	return a > b ? a : b;
}

static inline uint32_t serial_line_divide_up(uint32_t dividend, uint32_t divisor)
{
	return dividend / divisor + (dividend % divisor != 0U ? 1U : 0U);
}

static inline bool serial_line_is_valid(enum omnimodbus_parity parity, uint8_t stop_bits)
{
	return (unsigned int)parity <= OMNIMODBUS_PARITY_NONE && stop_bits <= 2U;
}

/* For valid settings; 0 means the default. */
static inline struct serial_line serial_line_of(uint32_t baud, enum omnimodbus_parity parity,
						uint8_t stop_bits, uint32_t silence_us)
{
	struct serial_line line = {.baud = baud != 0U ? baud : 19200U,
				   .stop_bits = stop_bits != 0U ? stop_bits : 1U};
	/* A start bit, 8 data bits, the parity bit and the stop bits. */
	const uint32_t bits =
		9U + (parity != OMNIMODBUS_PARITY_NONE ? 1U : 0U) + line.stop_bits;

	line.character_us = serial_line_divide_up(bits * 1000000U, line.baud);
	/* 3.5 characters, but 1750 us above 19200 baud (MSL 2.5.1.1). */
	line.silence_us = line.baud > 19200U ? 1750U
					     : serial_line_divide_up(bits * 3500000U, line.baud);
	line.silence_us = serial_line_larger(silence_us, line.silence_us);
	return line;
}

#endif /* SERIAL_LINE_H_ */
