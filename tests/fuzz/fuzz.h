/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * For the fuzz targets: each is one source file with the entry function that libFuzzer and other
 * fuzzers call.
 */
#ifndef FUZZ_H_
#define FUZZ_H_

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* Ends the program, which a fuzzer reports together with the input. */
#define REQUIRE(condition)                                                                         \
	do {                                                                                       \
		if (!(condition)) {                                                                \
			fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);    \
			abort();                                                                   \
		}                                                                                  \
	} while (0)

/* The next byte of the input, or 0 after its end. */
static inline uint8_t take_byte(const uint8_t **data, size_t *size)
{
	if (*size == 0U) {
		return 0U;
	}
	(*size)--;
	return *(*data)++;
}

/* A copy in a heap block of exactly this size, so that AddressSanitizer reports each access behind
 * it. The caller frees it. */
static inline uint8_t *exact_copy(const uint8_t *data, size_t size)
{
	uint8_t *copy = malloc(size > 0U ? size : 1U);

	REQUIRE(copy != NULL);
	if (size > 0U) {
		memcpy(copy, data, size);
	}
	return copy;
}

#endif /* FUZZ_H_ */
