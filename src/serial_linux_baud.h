/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: baud rates for which <termios.h> has no name.
 */
#ifndef SERIAL_LINUX_BAUD_H_
#define SERIAL_LINUX_BAUD_H_

#include <stdint.h>

/* Sets the rate of an open port for both directions and keeps all other settings. Returns 0 or an
 * errno value: ENOTSUP when the system or the driver does not offer this rate. */
int omb_serial_set_baud(int descriptor, uint32_t baud);

#endif /* SERIAL_LINUX_BAUD_H_ */
