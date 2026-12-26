/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Starts the client of a test server, or another program of a test. The including file defines
 * _POSIX_C_SOURCE or _XOPEN_SOURCE first.
 */
#ifndef RUN_COMMAND_H_
#define RUN_COMMAND_H_

#include "loopback.h"
#include <sys/wait.h>

/* An argument that is the name stands for the value. */
struct replacement {
	const char *name;
	char *value;
};

/* close_first is a descriptor that the command must not get, or -1. */
static inline pid_t run_program(char **command, const struct replacement *replacements,
				size_t count, int close_first)
{
	pid_t child;

	(void)fflush(stdout);
	child = fork();
	loopback_require(child >= 0, "fork");
	if (child == 0) {
		if (close_first >= 0) {
			(void)close(close_first);
		}
		for (char **argument = command; *argument != NULL; argument++) {
			for (size_t i = 0U; i < count; i++) {
				if (strcmp(*argument, replacements[i].name) == 0) {
					*argument = replacements[i].value;
					break;
				}
			}
		}
		(void)execv(command[0], command);
		perror(command[0]);
		_exit(127);
	}
	return child;
}

/* The argument {port} stands for the port. listener is a socket that the command must not get, or
 * -1. */
static inline pid_t run_command(char **command, uint16_t port, int listener)
{
	char port_text[8];

	(void)snprintf(port_text, sizeof(port_text), "%u", (unsigned int)port);
	return run_program(command, &(const struct replacement){"{port}", port_text}, 1U, listener);
}

/* The exit code of a command that has ended, after waitpid(). */
static inline int command_result(int status)
{
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

#endif /* RUN_COMMAND_H_ */
