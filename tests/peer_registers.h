/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The data of the test servers for the client examples: 100 holding registers from address 0, and
 * each one first holds ten times its address.
 */
#ifndef PEER_REGISTERS_H_
#define PEER_REGISTERS_H_

#include <omnimodbus/pdu.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PEER_REGISTERS 100U

static uint16_t peer_holding[PEER_REGISTERS];

static enum omnimodbus_result peer_read(const struct omnimodbus_access *access,
					enum omnimodbus_table table, uint16_t address,
					uint16_t quantity, uint16_t *registers)
{
	(void)access;
	if (table != OMNIMODBUS_HOLDING_REGISTERS) {
		return OMNIMODBUS_ILLEGAL_FUNCTION;
	}
	if ((size_t)address + quantity > PEER_REGISTERS) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	memcpy(registers, &peer_holding[address], quantity * sizeof(peer_holding[0]));
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result peer_write(const struct omnimodbus_access *access, uint16_t address,
					 uint16_t quantity, const uint16_t *registers)
{
	(void)access;
	if ((size_t)address + quantity > PEER_REGISTERS) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	memcpy(&peer_holding[address], registers, quantity * sizeof(peer_holding[0]));
	return OMNIMODBUS_OK;
}

static const struct omnimodbus_server_callbacks peer_callbacks = {
	.read_registers = peer_read,
	.write_registers = peer_write,
};

static void peer_registers_init(void)
{
	for (uint16_t i = 0U; i < PEER_REGISTERS; i++) {
		peer_holding[i] = (uint16_t)(10U * i);
	}
}

#endif /* PEER_REGISTERS_H_ */
