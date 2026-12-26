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
 * address 0. Each register first holds ten times its address. Call omnimodbus_server_run() in a
 * loop afterwards. Works on every transport. The unit is that of a slave on a serial line; on TCP
 * it has no effect. */
enum omnimodbus_result open_server(struct omnimodbus_server *server,
				   struct omnimodbus_transport *transport, uint8_t unit);

#endif /* SERVER_H_ */
