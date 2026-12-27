/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: the clock of the transports, on POSIX and on Zephyr. On POSIX, the including file defines
 * _POSIX_C_SOURCE first.
 */
#ifndef SYSTEM_CLOCK_H_
#define SYSTEM_CLOCK_H_

#include <stdint.h>

#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#else
#include <time.h>
#endif

static inline uint64_t system_now_us(void *context)
{
	(void)context;
#ifdef __ZEPHYR__
	return (uint64_t)k_ticks_to_us_floor64((uint64_t)k_uptime_ticks());
#else
	struct timespec now = {0};

	(void)clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint64_t)now.tv_sec * 1000000U + (uint64_t)now.tv_nsec / 1000U;
#endif
}

#endif /* SYSTEM_CLOCK_H_ */
