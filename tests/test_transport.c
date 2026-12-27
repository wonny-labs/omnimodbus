/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The time-out for poll(), on a simulated clock.
 */
#include "check.h"
#include "sim_transport.h"
#include <limits.h>

static struct sim sim;

static int timeout_in(uint64_t us)
{
	return omb_poll_timeout(&sim.transport, sim.now_us + us);
}

static void without_a_deadline_there_is_no_limit(void)
{
	sim_init(&sim);
	CHECK_INT(omb_poll_timeout(&sim.transport, OMB_NEVER), -1);
}

static void a_deadline_that_has_come_does_not_wait(void)
{
	sim_init(&sim);
	CHECK_INT(timeout_in(0U), 0);
	CHECK_INT(omb_poll_timeout(&sim.transport, sim.now_us - 1U), 0);
	CHECK_INT(omb_poll_timeout(&sim.transport, 0U), 0);
}

/* If it were rounded down, the loop would spin through the last part of a millisecond. */
static void a_part_of_a_millisecond_counts_as_a_whole_one(void)
{
	sim_init(&sim);
	CHECK_INT(timeout_in(1U), 1);
	CHECK_INT(timeout_in(999U), 1);
	CHECK_INT(timeout_in(1000U), 1);
	CHECK_INT(timeout_in(1001U), 2);
	CHECK_INT(timeout_in(250000U), 250);
}

/* A cast of such a time to int could be negative, and poll() would wait for ever. */
static void a_time_beyond_the_range_of_poll_becomes_the_longest_one(void)
{
	sim_init(&sim);
	CHECK_INT(timeout_in((uint64_t)INT_MAX * 1000U), INT_MAX);
	CHECK_INT(timeout_in((uint64_t)INT_MAX * 1000U + 1U), INT_MAX);
	CHECK_INT(timeout_in((uint64_t)UINT32_MAX * 1000U), INT_MAX);
	CHECK_INT(omb_poll_timeout(&sim.transport, OMB_NEVER - 1U), INT_MAX);
}

int main(void)
{
	RUN(without_a_deadline_there_is_no_limit);
	RUN(a_deadline_that_has_come_does_not_wait);
	RUN(a_part_of_a_millisecond_counts_as_a_whole_one);
	RUN(a_time_beyond_the_range_of_poll_becomes_the_longest_one);
	return check_result();
}
