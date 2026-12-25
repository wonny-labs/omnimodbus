/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The main function of a test server, on 127.0.0.1 only:
 *
 *   <server> [-p port] [command [argument...]]
 *
 * With a command, it runs the command, serves it, and ends with the exit code of the command. The
 * argument {port} stands for the port, which the system chooses without -p. Without a command, it
 * serves until it is interrupted.
 */
#ifndef PEER_MAIN_H_
#define PEER_MAIN_H_

#include "loopback.h"
#include <sys/wait.h>

/* Serves one connection until the other end closes it. Does not close it. */
typedef void (*peer_serve)(int connection);

static pid_t peer_start_command(char **command, uint16_t port, int listener)
{
	char port_text[8];
	pid_t child;

	(void)snprintf(port_text, sizeof(port_text), "%u", (unsigned int)port);
	(void)fflush(stdout);
	child = fork();
	loopback_require(child >= 0, "fork");
	if (child == 0) {
		(void)close(listener);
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

static int peer_main(int argc, char **argv, peer_serve serve)
{
	uint16_t port = 0U;
	char **command = &argv[1];
	pid_t child = 0;
	int status = 0;
	int listener;

	if (argc > 2 && strcmp(argv[1], "-p") == 0) {
		port = (uint16_t)strtoul(argv[2], NULL, 10);
		command = &argv[3];
	}
	listener = loopback_listen(AF_INET, &port, 4);
	if (*command == NULL) {
		printf("listening on 127.0.0.1 port %u; Ctrl-C ends it\n", (unsigned int)port);
		(void)fflush(stdout);
	} else {
		child = peer_start_command(command, port, listener);
	}
	while (child == 0 || waitpid(child, &status, WNOHANG) == 0) {
		struct pollfd entry = {.fd = listener, .events = POLLIN};

		if (poll(&entry, 1, 20) == 1) {
			int connection = accept(listener, NULL, NULL);

			if (connection >= 0) {
				serve(connection);
				(void)close(connection);
			}
		}
	}
	(void)close(listener);
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

#endif /* PEER_MAIN_H_ */
