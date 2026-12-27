/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A serial line without a serial port: two pseudo terminals, one for a slave and one for a master.
 *
 *   pty_pair [-e]
 *   pty_pair [-e] <command of the slave> -- <command of the master>
 *
 * Without commands, it prints the two devices and works until it is interrupted. With commands, it
 * runs both; the arguments {a} and {b} stand for the devices. It ends with the exit code of the
 * master, and ends the slave. The slave may open its device later than the master. With -e, the line
 * also returns the sent bytes, like some RS-485 circuits.
 *
 * A pseudo terminal passes bytes on at once, but a real line needs time for each. The slave would
 * answer before the request could have left, and a master drops such an answer, because on a real line
 * it can only be noise. So this program holds what one end sends for as long as a real line needs at
 * the baud rate of that end. It holds a frame as a whole. Below about 4800 baud, the longest frames
 * then take longer than the second that a master waits by default. A baud rate without a constant in
 * <termios.h> counts as 9600.
 */
#define _XOPEN_SOURCE 700

#include "pty.h"
#include "run_command.h"
#include <errno.h>
#include <signal.h>
#include <sys/ioctl.h>

/* If nobody receives at this end, the bytes are lost at some time, as on a real line. */
static void deliver(const struct pty *to, const uint8_t *data, size_t count)
{
	pty_require(write(to->line, data, count) >= 0 || errno == EAGAIN, "write to the line");
}

/* Passes on what one end has sent, after the time that a real line needs for it. */
static void pass(const struct pty *from, const struct pty *to, bool echo)
{
	uint8_t data[512];
	ssize_t count = read(from->line, data, sizeof(data));

	pty_require(count > 0, "read from the line");
	pty_line_time(from, (size_t)count);
	if (echo) {
		deliver(from, data, (size_t)count);
	}
	deliver(to, data, (size_t)count);
}

int main(int argc, char **argv)
{
	struct pty a;
	struct pty b;
	const struct replacement ends[] = {{"{a}", a.name}, {"{b}", b.name}};
	const bool echo = argc > 1 && strcmp(argv[1], "-e") == 0;
	const int first = echo ? 2 : 1;
	int separator = first;
	int status = 0;
	pid_t slave = 0;
	pid_t master = 0;

	while (separator < argc && strcmp(argv[separator], "--") != 0) {
		separator++;
	}
	if (argc > first && (separator == first || separator + 1 >= argc)) {
		fprintf(stderr, "usage: %s [-e] [<command of the slave> -- <command of the master>]\n",
			argv[0]);
		return 2;
	}
	pty_open(&a);
	pty_open(&b);
	pty_require(fcntl(a.line, F_SETFL, O_RDWR | O_NONBLOCK) == 0 &&
			    fcntl(b.line, F_SETFL, O_RDWR | O_NONBLOCK) == 0,
		    "fcntl");
	if (argc > first) {
		argv[separator] = NULL;
		slave = run_program(&argv[first], ends, 2U, -1);
		master = run_program(&argv[separator + 1], ends, 2U, -1);
	} else {
		printf("serial line between %s and %s; Ctrl-C ends it\n", a.name, b.name);
		(void)fflush(stdout);
	}
	while (master == 0 || waitpid(master, &status, WNOHANG) == 0) {
		struct pollfd entries[] = {{.fd = a.line, .events = POLLIN},
					   {.fd = b.line, .events = POLLIN}};

		/* A real port forgets that it was in exclusive use when a program is killed. This one
		 * would not, because it stays open here, and nobody could start the program again. */
		(void)ioctl(a.device, TIOCNXCL);
		(void)ioctl(b.device, TIOCNXCL);
		if (poll(entries, 2, 20) <= 0) {
			continue;
		}
		if ((entries[0].revents & POLLIN) != 0) {
			pass(&a, &b, echo);
		}
		if ((entries[1].revents & POLLIN) != 0) {
			pass(&b, &a, echo);
		}
	}
	(void)kill(slave, SIGKILL);
	(void)waitpid(slave, NULL, 0);
	pty_close(&a);
	pty_close(&b);
	return command_result(status);
}
