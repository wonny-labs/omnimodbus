/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A serial line between two programs that both open a device:
 *
 *   pty_pair <command of the slave> -- <command of the master>
 *
 * The arguments {a} and {b} stand for the devices of the two ends. It ends with the exit code of the
 * master, and ends the slave. The slave may open its device later than the master.
 */
#define _XOPEN_SOURCE 700

#include "pty.h"
#include "run_command.h"
#include <signal.h>

/* Passes on what one end has sent, after the time that a real line needs for it. */
static void pass(const struct pty *from, const struct pty *to)
{
	uint8_t data[512];
	ssize_t count = read(from->line, data, sizeof(data));

	pty_require(count > 0, "read from the line");
	pty_line_time(from, (size_t)count);
	pty_send(to, data, (size_t)count);
}

int main(int argc, char **argv)
{
	struct pty a;
	struct pty b;
	const struct replacement ends[] = {{"{a}", a.name}, {"{b}", b.name}};
	int separator = 1;
	int status = 0;
	pid_t slave;
	pid_t master;

	while (separator < argc && strcmp(argv[separator], "--") != 0) {
		separator++;
	}
	if (separator == 1 || separator + 1 >= argc) {
		return 2;
	}
	argv[separator] = NULL;
	pty_open(&a);
	pty_open(&b);
	slave = run_program(&argv[1], ends, 2U, -1);
	master = run_program(&argv[separator + 1], ends, 2U, -1);
	while (waitpid(master, &status, WNOHANG) == 0) {
		struct pollfd entries[] = {{.fd = a.line, .events = POLLIN},
					   {.fd = b.line, .events = POLLIN}};

		if (poll(entries, 2, 20) <= 0) {
			continue;
		}
		if ((entries[0].revents & POLLIN) != 0) {
			pass(&a, &b);
		}
		if ((entries[1].revents & POLLIN) != 0) {
			pass(&b, &a);
		}
	}
	(void)kill(slave, SIGKILL);
	(void)waitpid(slave, NULL, 0);
	pty_close(&a);
	pty_close(&b);
	return command_result(status);
}
