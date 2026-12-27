/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The server and the client of the tests, and plain sockets as the other end. All of them run in the
 * thread of the test, one step after the other: this works only because no step waits.
 */
#ifndef STATION_H_
#define STATION_H_

#include <errno.h>
#include <omnimodbus/client.h>
#include <omnimodbus/server.h>
#include <omnimodbus/tcp.h>
#include <zephyr/net/socket.h>
#include <zephyr/ztest.h>

#define MS          1000U
#define CONNECTIONS 3U
#define ENTRIES     (CONNECTIONS + 1U)

extern struct omnimodbus_tcp server_tcp;
extern struct omnimodbus_server server;
extern struct omnimodbus_tcp client_tcp;
extern struct omnimodbus_client client;

uint64_t now_us(void);

/* Register i of the server holds 1000 + i. */
void open_server(const char *address, uint16_t port);
/* Runs the server for 100 ms: long enough for all that has arrived. */
void settle(void);

/* The client of the library asks the server for a register. The result is that of the client. */
enum omnimodbus_result ask(uint16_t address, uint16_t *value);

/* A plain socket that is connected to the port of the server. */
int connect_here(void);
/* Sends a request on it and compares the reply. */
void check_exchange(int peer);
/* Whether the server closes the connection within a second. */
bool is_closed(int peer);

#endif /* STATION_H_ */
