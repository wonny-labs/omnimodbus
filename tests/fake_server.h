/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The data of a test server: four full tables, and the calls it received. It reports a call that
 * the module must never make.
 */
#ifndef FAKE_SERVER_H_
#define FAKE_SERVER_H_

#include "check.h"
#include <omnimodbus/pdu.h>

struct fake_server {
	/* One entry for each address, indexed by enum omb_table. */
	uint8_t bits[2][65536];
	uint16_t registers[2][65536];
	unsigned int reads;
	unsigned int writes;
	/* The call, counted from 1, that returns failing_result; 0 for none. */
	unsigned int failing_call;
	enum omb_result failing_result;
	const uint8_t *server_id;
	size_t server_id_length;
	/* What the last callback saw of the request. */
	uint8_t unit;
	const struct omb_peer_address *peer;
};

static struct fake_server *fake_server_of(const struct omb_access *access)
{
	struct fake_server *server = access->context;

	server->unit = access->unit;
	server->peer = access->peer;
	return server;
}

static enum omb_result fake_call_result(struct fake_server *server, unsigned int *count,
					uint16_t address, uint16_t quantity, uint16_t max)
{
	(*count)++;
	CHECK(quantity >= 1U && quantity <= max);
	CHECK((uint32_t)address + quantity <= 65536U);
	return server->reads + server->writes == server->failing_call ? server->failing_result
								      : OMB_OK;
}

static enum omb_result fake_read_bits(const struct omb_access *access,
				      enum omb_table table, uint16_t address,
				      uint16_t quantity, uint8_t *bits)
{
	struct fake_server *server = fake_server_of(access);

	CHECK(table == OMB_COILS || table == OMB_DISCRETE_INPUTS);
	/* Sets the unused bits too, which the module must clear. */
	memset(bits, 0xFF, OMB_BITS_TO_BYTES(quantity));
	for (uint32_t i = 0U; i < quantity; i++) {
		if (server->bits[table][address + i] == 0U) {
			bits[i / 8U] &= (uint8_t)~(1U << (i % 8U));
		}
	}
	return fake_call_result(server, &server->reads, address, quantity,
				OMB_READ_BITS_MAX);
}

static enum omb_result fake_read_registers(const struct omb_access *access,
					   enum omb_table table, uint16_t address,
					   uint16_t quantity, uint16_t *registers)
{
	struct fake_server *server = fake_server_of(access);

	CHECK(table == OMB_HOLDING_REGISTERS || table == OMB_INPUT_REGISTERS);
	memcpy(registers, &server->registers[table - OMB_HOLDING_REGISTERS][address],
	       quantity * sizeof(uint16_t));
	return fake_call_result(server, &server->reads, address, quantity,
				OMB_READ_REGISTERS_MAX);
}

static enum omb_result fake_write_coils(const struct omb_access *access,
					uint16_t address, uint16_t quantity,
					const uint8_t *bits)
{
	struct fake_server *server = fake_server_of(access);
	enum omb_result result = fake_call_result(server, &server->writes, address, quantity,
						  OMB_WRITE_BITS_MAX);

	if (result != OMB_OK) {
		return result;
	}
	for (uint32_t i = 0U; i < quantity; i++) {
		server->bits[OMB_COILS][address + i] = (bits[i / 8U] >> (i % 8U)) & 1U;
	}
	CHECK(quantity % 8U == 0U || bits[quantity / 8U] >> (quantity % 8U) == 0);
	return OMB_OK;
}

static enum omb_result fake_write_registers(const struct omb_access *access,
					    uint16_t address, uint16_t quantity,
					    const uint16_t *registers)
{
	struct fake_server *server = fake_server_of(access);
	enum omb_result result = fake_call_result(server, &server->writes, address, quantity,
						  OMB_WRITE_REGISTERS_MAX);

	if (result != OMB_OK) {
		return result;
	}
	memcpy(&server->registers[0][address], registers, quantity * sizeof(uint16_t));
	return OMB_OK;
}

static size_t fake_report_server_id(const struct omb_access *access, uint8_t *data,
				    size_t size)
{
	struct fake_server *server = fake_server_of(access);

	CHECK_INT(size, OMB_PDU_MAX - 2U);
	if (server->server_id_length > 0U && server->server_id_length <= size) {
		memcpy(data, server->server_id, server->server_id_length);
	}
	return server->server_id_length;
}

static const struct omb_server_callbacks fake_callbacks = {
	.read_bits = fake_read_bits,
	.read_registers = fake_read_registers,
	.write_coils = fake_write_coils,
	.write_registers = fake_write_registers,
	.report_server_id = fake_report_server_id,
};

#endif /* FAKE_SERVER_H_ */
