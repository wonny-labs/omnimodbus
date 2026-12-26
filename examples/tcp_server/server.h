/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SERVER_H_
#define SERVER_H_

#include <omnimodbus/server.h>

/* How many clients can be connected at the same time. */
#define CLIENTS 4U

/* Opens a server with 100 coils, discrete inputs, holding registers and input registers, each from
 * address 0. Each register first holds ten times its address. Call omb_server_run() in a loop
 * afterwards. Works on every transport. */
enum omb_result open_server(struct omb_server *server, struct omb_transport *transport);

#endif /* SERVER_H_ */
