/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Starts the client of a test server as a program of its own. The including file defines
 * _POSIX_C_SOURCE first.
 */
#ifndef RUN_COMMAND_H_
#define RUN_COMMAND_H_

#include "loopback.h"
#include <sys/wait.h>

/* The argument {port} stands for the port. listener is a socket that the command must not get, or
 * -1. */
static pid_t run_command(char **command, uint16_t port, int listener)
{
	char port_text[8];
	pid_t child;

	(void)snprintf(port_text, sizeof(port_text), "%u", (unsigned int)port);
	(void)fflush(stdout);
	child = fork();
	loopback_require(child >= 0, "fork");
	if (child == 0) {
		if (listener >= 0) {
			(void)close(listener);
		}
		for (char **argument = command; *argument != NULL; argument++) {
			if (strcmp(*argument, "{port}") == 0) {
				*argument = port_text;
			}
		}
		(void)execv(command[0], command);
		perror(command[0]);
		_exit(127);
	}
	return child;
}

/* The exit code of a command that has ended, after waitpid(). */
static int command_result(int status)
{
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

#endif /* RUN_COMMAND_H_ */
