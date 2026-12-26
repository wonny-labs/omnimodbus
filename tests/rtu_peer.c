/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A small RTU slave on a pseudo terminal, for the test of the master example and to try it by hand
 * without a serial port:
 *
 *   rtu_peer [-e] [command [argument...]]
 *
 * It is unit 1; peer_registers.h says which data it has. With a command, it runs the command, serves
 * it, and ends with its exit code; the argument {device} stands for the device of the line. Without
 * a command, it prints the device and serves until it is interrupted. With -e, the line returns the
 * bytes of the master, like some RS-485 circuits.
 *
 * It relies on a line without errors, so it is no example of a slave.
 */
#define _XOPEN_SOURCE 700

#include "peer_registers.h"
#include "pty.h"
#include "run_command.h"
#include <omnimodbus/rtu_frame.h>

#define UNIT     1U
#define PAUSE_MS 10 /* the master sends a request at once */

static struct pty pty;
static uint8_t data[OMNIMODBUS_RTU_FRAME_MAX + 8U];
static size_t length;

/* Answers the request in the received bytes, now that the line pauses. */
static void answer(void)
{
	struct omnimodbus_access access = {0};
	struct omnimodbus_rtu_request request;
	uint8_t reply[OMNIMODBUS_RTU_FRAME_MAX];
	size_t used;
	size_t reply_length;

	if (length > 0U && omnimodbus_rtu_next_request(data, length, OMNIMODBUS_RTU_PAUSED, UNIT,
						       &used, &request) == OMNIMODBUS_OK) {
		access.unit = request.unit;
		reply_length = omnimodbus_server_reply(&peer_callbacks, &access, request.pdu,
						       request.pdu_length,
						       &reply[OMNIMODBUS_RTU_HEADER_LENGTH],
						       OMNIMODBUS_PDU_MAX);
		if (request.unit != OMNIMODBUS_RTU_BROADCAST) {
			pty_line_time(&pty, length);
			pty_send(&pty, reply,
				 omnimodbus_rtu_frame_finish(reply, sizeof(reply), UNIT,
							     OMNIMODBUS_RTU_UNIT_MAX,
							     reply_length));
		}
	}
	length = 0U;
}

static void serve(bool echo)
{
	struct pollfd entry = {.fd = pty.line, .events = POLLIN};
	ssize_t count;

	if (poll(&entry, 1, PAUSE_MS) != 1) {
		answer();
		return;
	}
	if (length == sizeof(data)) {
		length = 0U; /* no request is that long */
	}
	count = read(pty.line, &data[length], sizeof(data) - length);
	pty_require(count > 0, "read from the line");
	if (echo) {
		pty_send(&pty, &data[length], (size_t)count);
	}
	length += (size_t)count;
}

int main(int argc, char **argv)
{
	const bool echo = argc > 1 && strcmp(argv[1], "-e") == 0;
	char **command = &argv[echo ? 2 : 1];
	pid_t child = 0;
	int status = 0;

	peer_registers_init();
	pty_open(&pty);
	if (*command == NULL) {
		printf("unit %u on %s, without parity; Ctrl-C ends it\n", UNIT, pty.name);
		(void)fflush(stdout);
	} else {
		child = run_program(command, &(const struct replacement){"{device}", pty.name}, 1U,
				    -1);
	}
	while (child == 0 || waitpid(child, &status, WNOHANG) == 0) {
		serve(echo);
	}
	pty_close(&pty);
	return command_result(status);
}
