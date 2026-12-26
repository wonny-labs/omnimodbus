/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The data of a server in arrays; server.h states the contract. Each function checks the whole
 * range before it touches an array.
 */
#include <omnimodbus/server.h>

#include <string.h>

#include <omnimodbus/convert.h>

static uint8_t check_range(uint16_t start, uint32_t count, uint16_t address, uint16_t quantity)
{
	if (count == 0U) {
		return OMNIMODBUS_ILLEGAL_FUNCTION;
	}
	if (address < start || (uint32_t)(address - start) + quantity > count) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	return OMNIMODBUS_OK;
}

static uint8_t read_bits(const struct omnimodbus_access *access, enum omnimodbus_table table,
			 uint16_t address, uint16_t quantity, uint8_t *bits)
{
	const struct omnimodbus_tables *tables = access->context;
	const struct omnimodbus_bit_table *from =
		table == OMNIMODBUS_COILS ? &tables->coils : &tables->discrete_inputs;
	uint8_t code = check_range(from->start, from->count, address, quantity);

	for (size_t i = 0U; code == OMNIMODBUS_OK && i < quantity; i++) {
		omnimodbus_set_bit(
			bits, i, omnimodbus_get_bit(from->bits, (size_t)address - from->start + i));
	}
	return code;
}

static uint8_t read_registers(const struct omnimodbus_access *access, enum omnimodbus_table table,
			      uint16_t address, uint16_t quantity, uint16_t *registers)
{
	const struct omnimodbus_tables *tables = access->context;
	const struct omnimodbus_register_table *from = table == OMNIMODBUS_HOLDING_REGISTERS
							       ? &tables->holding_registers
							       : &tables->input_registers;
	uint8_t code = check_range(from->start, from->count, address, quantity);

	if (code == OMNIMODBUS_OK) {
		memcpy(registers, &from->registers[address - from->start],
		       quantity * sizeof(*registers));
	}
	return code;
}

static uint8_t write_coils(const struct omnimodbus_access *access, uint16_t address,
			   uint16_t quantity, const uint8_t *bits)
{
	const struct omnimodbus_bit_table *to =
		&((const struct omnimodbus_tables *)access->context)->coils;
	uint8_t code = check_range(to->start, to->count, address, quantity);

	for (size_t i = 0U; code == OMNIMODBUS_OK && i < quantity; i++) {
		omnimodbus_set_bit(to->bits, (size_t)address - to->start + i,
				   omnimodbus_get_bit(bits, i));
	}
	return code;
}

static uint8_t write_registers(const struct omnimodbus_access *access, uint16_t address,
			       uint16_t quantity, const uint16_t *registers)
{
	const struct omnimodbus_register_table *to =
		&((const struct omnimodbus_tables *)access->context)->holding_registers;
	uint8_t code = check_range(to->start, to->count, address, quantity);

	if (code == OMNIMODBUS_OK) {
		memcpy(&to->registers[address - to->start], registers,
		       quantity * sizeof(*registers));
	}
	return code;
}

const struct omnimodbus_server_callbacks omnimodbus_table_callbacks = {
	.read_bits = read_bits,
	.read_registers = read_registers,
	.write_coils = write_coils,
	.write_registers = write_registers,
};
