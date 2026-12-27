/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: calculations with times, for the client and the server. A time is a 64-bit count of
 * microseconds that does not wrap.
 */
#ifndef TIMES_H_
#define TIMES_H_

#include <stdint.h>

/* ms after the start, or default_ms when ms is 0. */
static inline uint64_t after(uint64_t start_us, uint32_t ms, uint32_t default_ms)
{
	return start_us + (uint64_t)(ms != 0U ? ms : default_ms) * 1000U;
}

static inline uint64_t earlier(uint64_t a_us, uint64_t b_us)
{
	return a_us < b_us ? a_us : b_us;
}

static inline uint64_t later(uint64_t a_us, uint64_t b_us)
{
	return a_us > b_us ? a_us : b_us;
}

#endif /* TIMES_H_ */
