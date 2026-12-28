/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A TCP client in the event loop of a program: reads a register once a second and takes lines from the
 * standard input at any time, also while a reply is outstanding. One thread and one poll() call do
 * both, because the calls that start and step a request never wait.
 */
#define _POSIX_C_SOURCE 200809L

#include "../arguments.h"
#include <omnimodbus.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define PERIOD_US 1000000U

/* The other work of the program. Returns false at the end of the input. */
static bool take_input(bool in_request)
{
	char line[80];
	ssize_t length = read(STDIN_FILENO, line, sizeof(line) - 1U);

	if (length <= 0) {
		return false;
	}
	/* A terminal gives one line at a time, a file or pipe also several. */
	line[length] = '\0';
	if (line[length - 1] == '\n') {
		line[length - 1] = '\0';
	}
	printf("input%s: %s\n", in_request ? " during a request" : "", line);
	(void)fflush(stdout); /* before an error on stderr, also into a pipe */
	return true;
}

static void print_error(enum omb_result result, const struct omb_tcp *tcp)
{
	if (result == OMB_ERROR_SYSTEM) {
		fprintf(stderr, "%s: %s\n", omb_result_text(result),
			strerror(tcp->transport.system_error));
	} else {
		fprintf(stderr, "%s\n", omb_result_text(result));
	}
}

/* Reads count times, or for ever if count is 0. Returns the last result. */
static enum omb_result run(struct omb_client *client, const struct omb_tcp *tcp, uint16_t count)
{
	const struct omb_transport *transport = &tcp->transport;
	uint16_t value; /* the client uses it until the result is there */
	const struct omb_request request = {
		.unit = OMB_UNIT_TCP,
		.function = OMB_READ_HOLDING_REGISTERS,
		.address = 0,
		.quantity = 1,
		.registers = &value,
	};
	omb_pollfd input = {.fd = STDIN_FILENO, .events = POLLIN};
	enum omb_result result = OMB_OK;
	uint64_t next_read = 0U;
	bool in_request = false;

	for (unsigned int done = 0U; count == 0U || done < count;) {
		omb_pollfd entries[2] = {input};
		uint64_t now = transport->ops->now_us(transport->context);
		uint64_t until;
		size_t entry_count;

		/* 1. Start a request when its time has come. */
		if (!in_request && now >= next_read) {
			next_read = now + PERIOD_US;
			result = omb_client_start(client, &request);
			in_request = result == OMB_OK;
			if (!in_request) {
				print_error(result, tcp);
				return result;
			}
		}
		/* 2. Go on with it: send and receive what is possible now. */
		if (in_request) {
			result = omb_client_step(client);
			in_request = result == OMB_PENDING;
			if (result == OMB_OK) {
				printf("register 0: %u\n", value);
			} else if (!in_request) {
				print_error(result, tcp);
			}
			if (!in_request) {
				done++;
				continue;
			}
		}
		/* 3. Wait for the connection, the input or the next time, whichever comes first. The
		 * entries of the client change with each step. */
		until = in_request ? omb_client_deadline(client) : next_read;
		entry_count = 1U + omb_tcp_poll_entries(tcp, &entries[1], 1U);
		(void)fflush(stdout);
		(void)poll(entries, (nfds_t)entry_count, omb_poll_timeout(transport, until));

		/* 4. Do the other work. poll() ignores a negative descriptor. */
		if (entries[0].revents != 0 && !take_input(in_request)) {
			input.fd = -1;
		}
	}
	return result;
}

int main(int argc, char **argv)
{
	/* Each request that finds the connection closed connects again. */
	const struct omb_client_settings settings = {.reconnect = true};
	struct omb_tcp tcp;
	struct omb_client client = {0};
	enum omb_result result;
	uint16_t port;
	uint16_t count;

	if (argc != 4 || !get_number(argv[2], 1, &port) || !get_number(argv[3], 0, &count)) {
		fprintf(stderr,
			"usage: %s host port count\nReads holding register 0 once a second, count "
			"times; 0 means until it is\ninterrupted. Shows the lines of the "
			"standard input at once.\n",
			argv[0]);
		return 2;
	}
	/* Waits only for the lookup of a name, so call it before the loop. */
	result = omb_tcp_client_init(&tcp, argv[1], port);
	if (result == OMB_OK) {
		result = omb_client_open(&client, &tcp.transport, &settings);
	}
	if (result == OMB_OK) {
		result = run(&client, &tcp, count);
	} else {
		print_error(result, &tcp);
	}
	omb_client_close(&client);
	return result == OMB_OK ? 0 : 1;
}
