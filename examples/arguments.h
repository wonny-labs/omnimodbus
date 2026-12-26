/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef ARGUMENTS_H_
#define ARGUMENTS_H_

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

/* Reads a decimal number of the command line; false when it is none, or not in the range. */
static inline bool get_number(const char *text, uint16_t min, uint16_t *number)
{
	char *end;
	unsigned long value;

	/* strtoul() also takes a sign and spaces. */
	if (text[0] < '0' || text[0] > '9') {
		return false;
	}
	errno = 0;
	value = strtoul(text, &end, 10);
	*number = (uint16_t)value;
	return errno == 0 && *end == '\0' && value >= min && value <= UINT16_MAX;
}

#endif /* ARGUMENTS_H_ */
