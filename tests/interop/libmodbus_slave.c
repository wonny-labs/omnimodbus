/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * An RTU slave that uses libmodbus, for the interop test: unit 17 with 115200 baud and no parity. It
 * serves until it is ended. It is a program of its own, so that no other program links libmodbus,
 * and it is not installed. Written from the public reference only: https://libmodbus.org/reference/
 * Usage: <program> <device>
 */
#include "libmodbus_data.h"
#include <stdio.h>

#define UNIT       17
#define ERRORS_MAX 100 /* in a row: the device is gone */

int main(int argc, char **argv)
{
	uint8_t request[MODBUS_RTU_MAX_ADU_LENGTH];
	modbus_mapping_t *mapping = new_mapping();
	modbus_t *context = argc == 2 ? modbus_new_rtu(argv[1], 115200, 'N', 8, 1) : NULL;
	int errors = 0;

	if (mapping == NULL || context == NULL || modbus_set_slave(context, UNIT) != 0 ||
	    modbus_connect(context) != 0) {
		perror("libmodbus slave");
		return 2;
	}
	while (errors < ERRORS_MAX) {
		int length = modbus_receive(context, request);

		errors = length < 0 ? errors + 1 : 0;
		/* 0: the request was not for this slave. */
		if (length > 0) {
			(void)modbus_reply(context, request, length, mapping);
		}
	}
	modbus_close(context);
	modbus_free(context);
	modbus_mapping_free(mapping);
	return 1;
}
