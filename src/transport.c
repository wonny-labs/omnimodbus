/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * What every transport shares; the header states the contract.
 */
#include <omnimodbus/transport.h>

#include <limits.h>

int omb_poll_timeout(const struct omb_transport *transport, uint64_t until_us)
{
	uint64_t now_us;
	uint64_t left_ms = 0U;

	if (until_us == OMB_NEVER) {
		return -1;
	}
	now_us = transport->ops->now_us(transport->context);
	if (until_us > now_us) {
		left_ms = (until_us - now_us - 1U) / 1000U + 1U;
	}
	return left_ms < (uint64_t)INT_MAX ? (int)left_ms : INT_MAX;
}
