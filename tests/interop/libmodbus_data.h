/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The data of the libmodbus servers: 2000 values in each table. Input bit i is set when i is a
 * multiple of 3, and input register i holds 31 * i. Written from the public reference only:
 * https://libmodbus.org/reference/
 */
#ifndef LIBMODBUS_DATA_H_
#define LIBMODBUS_DATA_H_

#include <modbus.h>
#include <stddef.h>
#include <stdint.h>

#define TABLE_SIZE 2000

/* NULL when there is no memory. */
static modbus_mapping_t *new_mapping(void)
{
	modbus_mapping_t *mapping = modbus_mapping_new_start_address(0, TABLE_SIZE, 0, TABLE_SIZE, 0,
								     TABLE_SIZE, 0, TABLE_SIZE);

	for (int i = 0; mapping != NULL && i < TABLE_SIZE; i++) {
		mapping->tab_input_bits[i] = i % 3 == 0 ? 1 : 0;
		mapping->tab_input_registers[i] = (uint16_t)(i * 31);
	}
	return mapping;
}

#endif /* LIBMODBUS_DATA_H_ */
