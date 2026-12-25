/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Places test data at the very end of a heap block, so that AddressSanitizer reports an access of
 * one byte too many.
 */
#ifndef GUARDED_H_
#define GUARDED_H_

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GUARDED_SIZE 1024U

struct guarded {
	uint8_t *block;
};

/* The last length bytes of the block. */
static inline uint8_t *guarded_space(struct guarded *guarded, size_t length)
{
	if (guarded->block == NULL) {
		guarded->block = malloc(GUARDED_SIZE);
	}
	if (guarded->block == NULL || length > GUARDED_SIZE) {
		printf("no memory for the test data\n");
		exit(2);
	}
	return &guarded->block[GUARDED_SIZE - length];
}

static inline uint8_t *guarded_copy(struct guarded *guarded, const uint8_t *data, size_t length)
{
	uint8_t *copy = guarded_space(guarded, length);

	if (length > 0U) {
		memcpy(copy, data, length);
	}
	return copy;
}

#endif /* GUARDED_H_ */
