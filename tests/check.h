/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Checks of the host tests. A failed check is reported and counted, and the test goes on. Include
 * this file in one source of each test program.
 */
#ifndef CHECK_H_
#define CHECK_H_

#include <stdio.h>
#include <string.h>

static int check_failures;
static int check_tests;

#define CHECK(condition)                                                                           \
	do {                                                                                       \
		if (!(condition)) {                                                                \
			printf("  %s:%d: failed: %s\n", __FILE__, __LINE__, #condition);           \
			check_failures++;                                                          \
		}                                                                                  \
	} while (0)

#define CHECK_INT(actual, expected)                                                                \
	do {                                                                                       \
		long long actual_value = (long long)(actual);                                      \
		long long expected_value = (long long)(expected);                                  \
		if (actual_value != expected_value) {                                              \
			printf("  %s:%d: failed: %s is %lld, expected %lld\n", __FILE__, __LINE__, \
			       #actual, actual_value, expected_value);                             \
			check_failures++;                                                          \
		}                                                                                  \
	} while (0)

#define CHECK_BYTES(actual, expected, length) CHECK(memcmp((actual), (expected), (length)) == 0)

#define RUN(test)                                                                                  \
	do {                                                                                       \
		int failures_before = check_failures;                                              \
		test();                                                                            \
		check_tests++;                                                                     \
		printf("%s %s\n", check_failures == failures_before ? "ok    " : "FAILED", #test); \
	} while (0)

static inline int check_result(void)
{
	printf("%d tests, %d failed checks\n", check_tests, check_failures);
	return check_failures == 0 ? 0 : 1;
}

#endif /* CHECK_H_ */
