/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: baud rates for which <termios.h> has no name.
 */
#ifndef SERIAL_LINUX_BAUD_H_
#define SERIAL_LINUX_BAUD_H_

#include <stdint.h>

/* For the second argument of ioctl(): glibc has an unsigned long there, but POSIX and musl an int. */
#ifdef __GLIBC__
#define IOCTL_REQUEST(request) (request)
#else
#define IOCTL_REQUEST(request) ((int)(request))
#endif

/* Sets the rate of an open port for both directions and keeps all other settings. Returns 0 or an
 * errno value: ENOTSUP when the system or the driver does not offer this rate. */
int omnimodbus_serial_set_baud(int descriptor, uint32_t baud);

#endif /* SERIAL_LINUX_BAUD_H_ */
