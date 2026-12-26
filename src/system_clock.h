/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: the clock of the transports, on POSIX and on Zephyr, and its times for poll(). On POSIX,
 * the including file defines _POSIX_C_SOURCE first.
 */
#ifndef SYSTEM_CLOCK_H_
#define SYSTEM_CLOCK_H_

#include <limits.h>
#include <stdint.h>

#include <omnimodbus/transport.h>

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

/* The time until until_us for poll(). It can be shorter, because poll() has a smaller range. */
static inline int system_poll_timeout(uint64_t until_us)
{
	uint64_t now_us = system_now_us(NULL);
	uint64_t left_ms = 0U;

	if (until_us == OMNIMODBUS_NEVER) {
		return -1;
	}
	if (until_us > now_us) {
		/* Rounded up; otherwise the last part of a millisecond would be a busy loop. */
		left_ms = (until_us - now_us - 1U) / 1000U + 1U;
	}
	return (int)(left_ms < INT_MAX ? left_ms : INT_MAX);
}

#endif /* SYSTEM_CLOCK_H_ */
