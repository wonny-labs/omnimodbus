/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * What the files of this test share: a slave and a master, of which a test uses one, and frames for
 * the far end of the line.
 */
#ifndef STATION_H_
#define STATION_H_

#include "line.h"
#include <omnimodbus.h>

#define UNIT  9U
#define OTHER 10U /* a unit that is not here */
#define MS    1000U

extern struct omnimodbus_serial serial;
extern struct omnimodbus_server server;
extern struct omnimodbus_client client;
extern uint16_t registers[130]; /* the holding registers of the slave */
extern const struct omnimodbus_serial_settings line_settings;

uint64_t now_us(void);
/* Prepares the port for the line of the test and opens the slave, or the master. */
void open_slave(const struct omnimodbus_serial_settings *settings);
void open_master(const struct omnimodbus_serial_settings *settings);
/* Runs the slave for this time. */
void serve(uint32_t ms);
/* The length of the frame, whose PDU is at frame[1]. */
size_t finish(uint8_t *frame, uint8_t unit, size_t pdu_length);
/* The far end sends a request with an address and a value, after a pause. */
void put_request(uint8_t unit, uint8_t function, uint16_t address, uint16_t value);
/* The UART has sent this one frame, and nothing else. */
void check_sent(uint8_t unit, const uint8_t *pdu, size_t pdu_length);

#endif /* STATION_H_ */
