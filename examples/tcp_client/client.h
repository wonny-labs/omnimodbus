/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CLIENT_H_
#define CLIENT_H_

#include <omnimodbus/client.h>

/* Writes write_quantity holding registers from address on, if that is not 0, and then reads
 * quantity registers from the same address. Works on every transport. */
enum omnimodbus_result write_and_read(struct omnimodbus_transport *transport, uint8_t unit,
				      uint16_t address, const uint16_t *write,
				      uint16_t write_quantity, uint16_t *registers,
				      uint16_t quantity);

#endif /* CLIENT_H_ */
