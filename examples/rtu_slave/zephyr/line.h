/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The serial line of the RTU examples on Zephyr. The settings are in Kconfig. The UART and the pins of
 * an RS-485 transceiver are in the devicetree, in the node "zephyr,user"; see the files in boards/.
 */
#ifndef LINE_H_
#define LINE_H_

#include <omnimodbus/serial_zephyr.h>

#define LINE_NODE DT_PATH(zephyr_user)

static inline enum omb_result prepare_line(struct omb_serial *serial)
{
	const struct omb_serial_settings settings = {
		.baud = CONFIG_EXAMPLE_BAUD,
		.parity = IS_ENABLED(CONFIG_EXAMPLE_PARITY_EVEN)  ? OMB_PARITY_EVEN
			  : IS_ENABLED(CONFIG_EXAMPLE_PARITY_ODD) ? OMB_PARITY_ODD
								  : OMB_PARITY_NONE,
		.stop_bits = CONFIG_EXAMPLE_STOP_BITS,
		.driver_enable = GPIO_DT_SPEC_GET_OR(LINE_NODE, driver_enable_gpios, {0}),
		.receiver_enable = GPIO_DT_SPEC_GET_OR(LINE_NODE, receiver_enable_gpios, {0}),
		.piece_gap_ms = CONFIG_EXAMPLE_PIECE_GAP_MS,
	};

	return omb_serial_zephyr_init(serial, DEVICE_DT_GET(DT_PHANDLE(LINE_NODE, serial)),
				      &settings);
}

#endif /* LINE_H_ */
