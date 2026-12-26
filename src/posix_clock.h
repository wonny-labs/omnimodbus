/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: the clock of the transports on POSIX, and its times for poll(). The including file defines
 * _POSIX_C_SOURCE first.
 */
#ifndef POSIX_CLOCK_H_
#define POSIX_CLOCK_H_

#include <limits.h>
#include <stdint.h>
#include <time.h>

#include <omnimodbus/transport.h>

static inline uint64_t posix_now_us(void *context)
{
	struct timespec now = {0};

	(void)context;
	(void)clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint64_t)now.tv_sec * 1000000U + (uint64_t)now.tv_nsec / 1000U;
}

/* The time until until_us for poll(). It can be shorter, because poll() has a smaller range. */
static inline int posix_poll_timeout(uint64_t until_us)
{
	uint64_t now_us = posix_now_us(NULL);
	uint64_t left_ms = 0U;

	if (until_us == OMB_NEVER) {
		return -1;
	}
	if (until_us > now_us) {
		/* Rounded up; otherwise the last part of a millisecond would be a busy loop. */
		left_ms = (until_us - now_us - 1U) / 1000U + 1U;
	}
	return (int)(left_ms < INT_MAX ? left_ms : INT_MAX);
}

#endif /* POSIX_CLOCK_H_ */
