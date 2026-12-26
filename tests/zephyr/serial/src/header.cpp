/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The header of the serial transport in C++. Both languages must see an object of the same size.
 */
#include <omnimodbus.h>

extern "C" {
extern const size_t size_of_serial;
size_t size_of_serial_in_cpp(void);
}

size_t size_of_serial_in_cpp(void)
{
	return sizeof(struct omnimodbus_serial);
}
