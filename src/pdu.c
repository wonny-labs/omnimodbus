/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The Modbus protocol data unit; the header states the contract.
 *
 * Quantities and lengths are size_t or uint32_t in every sum and comparison: a 16-bit sum of
 * address and quantity would wrap to a valid address.
 */
#include <omnimodbus/pdu.h>

#include <string.h>

#define ADDRESS_COUNT          65536U
#define EXCEPTION_REPLY_LENGTH 2U
#define EXCEPTION_CODE_MAX     0x0BU
#define COIL_ON                0xFF00U
#define COIL_OFF               0x0000U

/* Function code and two 16-bit fields: a read request, a single write, and the reply to a write. */
#define SHORT_PDU_LENGTH         5U
#define MASK_WRITE_LENGTH        7U
/* Up to and including the byte count, before the values. */
#define WRITE_HEADER_LENGTH      6U
#define READ_WRITE_HEADER_LENGTH 10U
#define READ_REPLY_HEADER_LENGTH 2U

static void put_u16(uint8_t *to, uint16_t value)
{
	to[0] = (uint8_t)(value >> 8);
	to[1] = (uint8_t)value;
}

static uint16_t get_u16(const uint8_t *from)
{
	return (uint16_t)((from[0] << 8) | from[1]);
}

static void put_registers(uint8_t *to, const uint16_t *registers, size_t quantity)
{
	for (size_t i = 0U; i < quantity; i++) {
		put_u16(&to[2U * i], registers[i]);
	}
}

void omnimodbus_get_registers(uint16_t *registers, const uint8_t *data, size_t quantity)
{
	for (size_t i = 0U; i < quantity; i++) {
		registers[i] = get_u16(&data[2U * i]);
	}
}

static void clear_unused_bits(uint8_t *bits, size_t quantity)
{
	if (quantity % 8U != 0U) {
		bits[quantity / 8U] &= (uint8_t)((1U << (quantity % 8U)) - 1U);
	}
}

void omnimodbus_copy_bits(uint8_t *to, const uint8_t *from, size_t quantity)
{
	if (quantity == 0U) {
		return;
	}
	memcpy(to, from, OMNIMODBUS_BITS_TO_BYTES(quantity));
	clear_unused_bits(to, quantity);
}

static bool quantity_is_valid(uint16_t quantity, uint16_t max)
{
	return quantity >= 1U && quantity <= max;
}

static bool range_is_valid(uint16_t address, uint16_t quantity)
{
	return (uint32_t)address + quantity <= ADDRESS_COUNT;
}

static size_t put_short_pdu(uint8_t *pdu, uint8_t function, uint16_t address, uint16_t value)
{
	pdu[0] = function;
	put_u16(&pdu[1], address);
	put_u16(&pdu[3], value);
	return SHORT_PDU_LENGTH;
}

size_t omnimodbus_request_read(uint8_t *pdu, size_t size, uint8_t function, uint16_t address,
			       uint16_t quantity)
{
	uint16_t max;

	switch (function) {
	case OMNIMODBUS_READ_COILS:
	case OMNIMODBUS_READ_DISCRETE_INPUTS:
		max = OMNIMODBUS_READ_BITS_MAX;
		break;
	case OMNIMODBUS_READ_HOLDING_REGISTERS:
	case OMNIMODBUS_READ_INPUT_REGISTERS:
		max = OMNIMODBUS_READ_REGISTERS_MAX;
		break;
	default:
		return 0U;
	}
	if (!quantity_is_valid(quantity, max) || !range_is_valid(address, quantity) ||
	    size < SHORT_PDU_LENGTH) {
		return 0U;
	}
	return put_short_pdu(pdu, function, address, quantity);
}

/* The part of a multiple write before the values, or 0 when the request is not valid. */
static size_t put_write_header(uint8_t *pdu, size_t size, uint8_t function, uint16_t address,
			       uint16_t quantity, uint16_t max, size_t bytes)
{
	if (!quantity_is_valid(quantity, max) || !range_is_valid(address, quantity) ||
	    size < WRITE_HEADER_LENGTH + bytes) {
		return 0U;
	}
	(void)put_short_pdu(pdu, function, address, quantity);
	pdu[SHORT_PDU_LENGTH] = (uint8_t)bytes;
	return WRITE_HEADER_LENGTH;
}

size_t omnimodbus_request_write_coils(uint8_t *pdu, size_t size, uint8_t function, uint16_t address,
				      uint16_t quantity, const uint8_t *bits)
{
	size_t bytes = OMNIMODBUS_BITS_TO_BYTES(quantity);

	if (function == OMNIMODBUS_WRITE_SINGLE_COIL) {
		if (quantity != 1U || size < SHORT_PDU_LENGTH) {
			return 0U;
		}
		return put_short_pdu(pdu, function, address,
				     (bits[0] & 1U) != 0U ? COIL_ON : COIL_OFF);
	}
	if (function != OMNIMODBUS_WRITE_MULTIPLE_COILS ||
	    put_write_header(pdu, size, function, address, quantity, OMNIMODBUS_WRITE_BITS_MAX,
			     bytes) == 0U) {
		return 0U;
	}
	omnimodbus_copy_bits(&pdu[WRITE_HEADER_LENGTH], bits, quantity);
	return WRITE_HEADER_LENGTH + bytes;
}

size_t omnimodbus_request_write_registers(uint8_t *pdu, size_t size, uint8_t function,
					  uint16_t address, uint16_t quantity,
					  const uint16_t *registers)
{
	size_t bytes = 2U * (size_t)quantity;

	if (function == OMNIMODBUS_WRITE_SINGLE_REGISTER) {
		if (quantity != 1U || size < SHORT_PDU_LENGTH) {
			return 0U;
		}
		return put_short_pdu(pdu, function, address, registers[0]);
	}
	if (function != OMNIMODBUS_WRITE_MULTIPLE_REGISTERS ||
	    put_write_header(pdu, size, function, address, quantity, OMNIMODBUS_WRITE_REGISTERS_MAX,
			     bytes) == 0U) {
		return 0U;
	}
	put_registers(&pdu[WRITE_HEADER_LENGTH], registers, quantity);
	return WRITE_HEADER_LENGTH + bytes;
}

size_t omnimodbus_request_report_server_id(uint8_t *pdu, size_t size)
{
	if (size < 1U) {
		return 0U;
	}
	pdu[0] = OMNIMODBUS_REPORT_SERVER_ID;
	return 1U;
}

size_t omnimodbus_request_mask_write_register(uint8_t *pdu, size_t size, uint16_t address,
					      uint16_t and_mask, uint16_t or_mask)
{
	if (size < MASK_WRITE_LENGTH) {
		return 0U;
	}
	(void)put_short_pdu(pdu, OMNIMODBUS_MASK_WRITE_REGISTER, address, and_mask);
	put_u16(&pdu[5], or_mask);
	return MASK_WRITE_LENGTH;
}

size_t omnimodbus_request_write_read_registers(uint8_t *pdu, size_t size, uint16_t write_address,
					       uint16_t write_quantity, const uint16_t *registers,
					       uint16_t read_address, uint16_t read_quantity)
{
	size_t bytes = 2U * (size_t)write_quantity;

	if (!quantity_is_valid(write_quantity, OMNIMODBUS_READ_WRITE_REGISTERS_MAX) ||
	    !quantity_is_valid(read_quantity, OMNIMODBUS_READ_REGISTERS_MAX) ||
	    !range_is_valid(write_address, write_quantity) ||
	    !range_is_valid(read_address, read_quantity) ||
	    size < READ_WRITE_HEADER_LENGTH + bytes) {
		return 0U;
	}
	/* The read comes first in the message, although the server writes first. */
	(void)put_short_pdu(pdu, OMNIMODBUS_READ_WRITE_REGISTERS, read_address, read_quantity);
	put_u16(&pdu[5], write_address);
	put_u16(&pdu[7], write_quantity);
	pdu[9] = (uint8_t)bytes;
	put_registers(&pdu[READ_WRITE_HEADER_LENGTH], registers, write_quantity);
	return READ_WRITE_HEADER_LENGTH + bytes;
}

/* The bytes of a request that omnimodbus_reply_check() reads. */
static size_t request_length_needed(uint8_t function)
{
	switch (function) {
	case OMNIMODBUS_REPORT_SERVER_ID:
		return 1U;
	case OMNIMODBUS_MASK_WRITE_REGISTER:
		return MASK_WRITE_LENGTH;
	default:
		return SHORT_PDU_LENGTH;
	}
}

/* The reply to a write repeats the first bytes of the request (APS 6.5, 6.6, 6.11, 6.12, 6.16). */
static enum omnimodbus_result check_echo(const uint8_t *request, const uint8_t *reply,
					 size_t reply_length, size_t length)
{
	if (reply_length != length || memcmp(reply, request, length) != 0) {
		return OMNIMODBUS_ERROR_MALFORMED;
	}
	return OMNIMODBUS_OK;
}

enum omnimodbus_result omnimodbus_reply_check(const uint8_t *request, size_t request_length,
					      const uint8_t *reply, size_t reply_length,
					      const uint8_t **data)
{
	size_t bytes;

	*data = NULL;
	if (request_length == 0U || request_length < request_length_needed(request[0]) ||
	    reply_length == 0U || reply_length > OMNIMODBUS_PDU_MAX) {
		return OMNIMODBUS_ERROR_MALFORMED;
	}
	if (reply[0] == (request[0] | OMNIMODBUS_EXCEPTION_FLAG)) {
		/* 0 would pass for OMNIMODBUS_OK, and APS 7 defines no exception code above
		 * 0x0B. */
		if (reply_length != EXCEPTION_REPLY_LENGTH || reply[1] == 0U ||
		    reply[1] > EXCEPTION_CODE_MAX) {
			return OMNIMODBUS_ERROR_MALFORMED;
		}
		return (enum omnimodbus_result)reply[1];
	}
	if (reply[0] != request[0]) {
		return OMNIMODBUS_ERROR_FUNCTION_MISMATCH;
	}

	switch (request[0]) {
	case OMNIMODBUS_READ_COILS:
	case OMNIMODBUS_READ_DISCRETE_INPUTS:
		bytes = OMNIMODBUS_BITS_TO_BYTES(get_u16(&request[3]));
		break;
	case OMNIMODBUS_READ_HOLDING_REGISTERS:
	case OMNIMODBUS_READ_INPUT_REGISTERS:
	case OMNIMODBUS_READ_WRITE_REGISTERS:
		bytes = 2U * (size_t)get_u16(&request[3]);
		break;
	case OMNIMODBUS_REPORT_SERVER_ID:
		/* The device chooses the length, but it sends at least its run indicator. */
		if (reply_length <= READ_REPLY_HEADER_LENGTH) {
			return OMNIMODBUS_ERROR_MALFORMED;
		}
		bytes = reply_length - READ_REPLY_HEADER_LENGTH;
		break;
	case OMNIMODBUS_WRITE_SINGLE_COIL:
	case OMNIMODBUS_WRITE_SINGLE_REGISTER:
	case OMNIMODBUS_WRITE_MULTIPLE_COILS:
	case OMNIMODBUS_WRITE_MULTIPLE_REGISTERS:
		return check_echo(request, reply, reply_length, SHORT_PDU_LENGTH);
	case OMNIMODBUS_MASK_WRITE_REGISTER:
		return check_echo(request, reply, reply_length, MASK_WRITE_LENGTH);
	default:
		return OMNIMODBUS_ERROR_MALFORMED;
	}
	if (reply_length != READ_REPLY_HEADER_LENGTH + bytes || reply[1] != bytes) {
		return OMNIMODBUS_ERROR_MALFORMED;
	}
	*data = &reply[READ_REPLY_HEADER_LENGTH];
	return OMNIMODBUS_OK;
}

/* The functions serve_*() carry out one request, whose function code is known and whose length is
 * at least 1. They write the reply after the function code, set its length and return
 * OMNIMODBUS_OK, or return an exception code. Each checks in the order of the state diagrams in APS
 *     6: the quantity
 * together with the length, then the address, then the access. A buffer is zero before a callback
 * fills it, so that a callback that leaves a part of it never sends old memory to the client. */
struct exchange {
	const struct omnimodbus_server_callbacks *callbacks;
	const struct omnimodbus_access *access;
	const uint8_t *request;
	size_t request_length;
	uint8_t *reply;
	size_t reply_length;
};

/* What the client gets for the exception code that a callback returned. */
static enum omnimodbus_result callback_result(uint8_t code)
{
	return code <= EXCEPTION_CODE_MAX ? (enum omnimodbus_result)code
					  : OMNIMODBUS_SERVER_DEVICE_FAILURE;
}

static enum omnimodbus_result serve_read_bits(struct exchange *exchange,
					      enum omnimodbus_table table)
{
	const uint8_t *request = exchange->request;
	enum omnimodbus_result result;
	uint8_t *bits = &exchange->reply[READ_REPLY_HEADER_LENGTH];
	uint16_t address;
	uint16_t quantity;
	size_t bytes;

	if (exchange->request_length != SHORT_PDU_LENGTH) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	address = get_u16(&request[1]);
	quantity = get_u16(&request[3]);
	if (!quantity_is_valid(quantity, OMNIMODBUS_READ_BITS_MAX)) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	if (!range_is_valid(address, quantity)) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	bytes = OMNIMODBUS_BITS_TO_BYTES(quantity);
	memset(bits, 0, bytes);
	result = callback_result(
		exchange->callbacks->read_bits(exchange->access, table, address, quantity, bits));
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	clear_unused_bits(bits, quantity);
	exchange->reply[1] = (uint8_t)bytes;
	exchange->reply_length = READ_REPLY_HEADER_LENGTH + bytes;
	return OMNIMODBUS_OK;
}

/* The range must be valid. */
static enum omnimodbus_result reply_with_registers(struct exchange *exchange,
						   enum omnimodbus_table table, uint16_t address,
						   uint16_t quantity)
{
	uint16_t registers[OMNIMODBUS_READ_REGISTERS_MAX] = {0};
	enum omnimodbus_result result = callback_result(exchange->callbacks->read_registers(
		exchange->access, table, address, quantity, registers));

	if (result != OMNIMODBUS_OK) {
		return result;
	}
	put_registers(&exchange->reply[READ_REPLY_HEADER_LENGTH], registers, quantity);
	exchange->reply[1] = (uint8_t)(2U * quantity);
	exchange->reply_length = READ_REPLY_HEADER_LENGTH + 2U * (size_t)quantity;
	return OMNIMODBUS_OK;
}

/* The range must be valid, and quantity * 2 bytes must follow data. */
static enum omnimodbus_result write_registers(const struct exchange *exchange, uint16_t address,
					      uint16_t quantity, const uint8_t *data)
{
	uint16_t registers[OMNIMODBUS_WRITE_REGISTERS_MAX];

	omnimodbus_get_registers(registers, data, quantity);
	return callback_result(exchange->callbacks->write_registers(exchange->access, address,
								    quantity, registers));
}

static enum omnimodbus_result serve_read_registers(struct exchange *exchange,
						   enum omnimodbus_table table)
{
	const uint8_t *request = exchange->request;
	uint16_t address;
	uint16_t quantity;

	if (exchange->request_length != SHORT_PDU_LENGTH) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	address = get_u16(&request[1]);
	quantity = get_u16(&request[3]);
	if (!quantity_is_valid(quantity, OMNIMODBUS_READ_REGISTERS_MAX)) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	if (!range_is_valid(address, quantity)) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	return reply_with_registers(exchange, table, address, quantity);
}

/* The reply to a write repeats the first bytes of the request. */
static enum omnimodbus_result reply_with_echo(struct exchange *exchange, size_t length)
{
	memcpy(exchange->reply, exchange->request, length);
	exchange->reply_length = length;
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result serve_write_single_coil(struct exchange *exchange)
{
	const uint8_t *request = exchange->request;
	enum omnimodbus_result result;
	uint16_t value;
	uint8_t bit;

	if (exchange->request_length != SHORT_PDU_LENGTH) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	value = get_u16(&request[3]);
	if (value != COIL_ON && value != COIL_OFF) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	bit = value == COIL_ON ? 1U : 0U;
	result = callback_result(exchange->callbacks->write_coils(exchange->access,
								  get_u16(&request[1]), 1U, &bit));
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	return reply_with_echo(exchange, SHORT_PDU_LENGTH);
}

static enum omnimodbus_result serve_write_single_register(struct exchange *exchange)
{
	const uint8_t *request = exchange->request;
	enum omnimodbus_result result;

	if (exchange->request_length != SHORT_PDU_LENGTH) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	result = write_registers(exchange, get_u16(&request[1]), 1U, &request[3]);
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	return reply_with_echo(exchange, SHORT_PDU_LENGTH);
}

static enum omnimodbus_result serve_write_coils(struct exchange *exchange)
{
	const uint8_t *request = exchange->request;
	uint8_t bits[OMNIMODBUS_BITS_TO_BYTES(OMNIMODBUS_WRITE_BITS_MAX)];
	enum omnimodbus_result result;
	uint16_t address;
	uint16_t quantity;
	size_t bytes;

	if (exchange->request_length < WRITE_HEADER_LENGTH) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	address = get_u16(&request[1]);
	quantity = get_u16(&request[3]);
	bytes = OMNIMODBUS_BITS_TO_BYTES(quantity);
	if (!quantity_is_valid(quantity, OMNIMODBUS_WRITE_BITS_MAX) || request[5] != bytes ||
	    exchange->request_length != WRITE_HEADER_LENGTH + bytes) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	if (!range_is_valid(address, quantity)) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	omnimodbus_copy_bits(bits, &request[WRITE_HEADER_LENGTH], quantity);
	result = callback_result(
		exchange->callbacks->write_coils(exchange->access, address, quantity, bits));
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	return reply_with_echo(exchange, SHORT_PDU_LENGTH);
}

static enum omnimodbus_result serve_write_registers(struct exchange *exchange)
{
	const uint8_t *request = exchange->request;
	enum omnimodbus_result result;
	uint16_t address;
	uint16_t quantity;
	size_t bytes;

	if (exchange->request_length < WRITE_HEADER_LENGTH) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	address = get_u16(&request[1]);
	quantity = get_u16(&request[3]);
	bytes = 2U * (size_t)quantity;
	if (!quantity_is_valid(quantity, OMNIMODBUS_WRITE_REGISTERS_MAX) || request[5] != bytes ||
	    exchange->request_length != WRITE_HEADER_LENGTH + bytes) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	if (!range_is_valid(address, quantity)) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	result = write_registers(exchange, address, quantity, &request[WRITE_HEADER_LENGTH]);
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	return reply_with_echo(exchange, SHORT_PDU_LENGTH);
}

static enum omnimodbus_result serve_report_server_id(struct exchange *exchange)
{
	uint8_t *data = &exchange->reply[READ_REPLY_HEADER_LENGTH];
	size_t size = OMNIMODBUS_PDU_MAX - READ_REPLY_HEADER_LENGTH;
	size_t length;

	if (exchange->request_length != 1U) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	memset(data, 0, size);
	length = exchange->callbacks->report_server_id(exchange->access, data, size);
	if (length == 0U || length > size) {
		return OMNIMODBUS_SERVER_DEVICE_FAILURE;
	}
	exchange->reply[1] = (uint8_t)length;
	exchange->reply_length = READ_REPLY_HEADER_LENGTH + length;
	return OMNIMODBUS_OK;
}

static enum omnimodbus_result serve_mask_write_register(struct exchange *exchange)
{
	const struct omnimodbus_server_callbacks *callbacks = exchange->callbacks;
	const uint8_t *request = exchange->request;
	enum omnimodbus_result result;
	uint16_t address;
	uint16_t and_mask;
	uint16_t or_mask;
	uint16_t value = 0U;

	if (exchange->request_length != MASK_WRITE_LENGTH) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	address = get_u16(&request[1]);
	and_mask = get_u16(&request[3]);
	or_mask = get_u16(&request[5]);
	result = callback_result(callbacks->read_registers(
		exchange->access, OMNIMODBUS_HOLDING_REGISTERS, address, 1U, &value));
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	value = (uint16_t)((value & and_mask) | (or_mask & (uint16_t)~and_mask));
	result =
		callback_result(callbacks->write_registers(exchange->access, address, 1U, &value));
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	return reply_with_echo(exchange, exchange->request_length);
}

static enum omnimodbus_result serve_read_write_registers(struct exchange *exchange)
{
	const uint8_t *request = exchange->request;
	enum omnimodbus_result result;
	uint16_t read_address;
	uint16_t read_quantity;
	uint16_t write_address;
	uint16_t write_quantity;
	size_t bytes;

	if (exchange->request_length < READ_WRITE_HEADER_LENGTH) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	read_address = get_u16(&request[1]);
	read_quantity = get_u16(&request[3]);
	write_address = get_u16(&request[5]);
	write_quantity = get_u16(&request[7]);
	bytes = 2U * (size_t)write_quantity;
	if (!quantity_is_valid(read_quantity, OMNIMODBUS_READ_REGISTERS_MAX) ||
	    !quantity_is_valid(write_quantity, OMNIMODBUS_READ_WRITE_REGISTERS_MAX) ||
	    request[9] != bytes || exchange->request_length != READ_WRITE_HEADER_LENGTH + bytes) {
		return OMNIMODBUS_ILLEGAL_DATA_VALUE;
	}
	if (!range_is_valid(read_address, read_quantity) ||
	    !range_is_valid(write_address, write_quantity)) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	/* This read only shows whether the address is good, because APS 6.17, figure 27 checks that
	 * before the write. The read after the write replaces its values. */
	result = reply_with_registers(exchange, OMNIMODBUS_HOLDING_REGISTERS, read_address,
				      read_quantity);
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	/* The write comes before the read (APS 6.17), so the reply shows its effect. */
	result = write_registers(exchange, write_address, write_quantity,
				 &request[READ_WRITE_HEADER_LENGTH]);
	if (result != OMNIMODBUS_OK) {
		return result;
	}
	return reply_with_registers(exchange, OMNIMODBUS_HOLDING_REGISTERS, read_address,
				    read_quantity);
}

/* The callback writes the whole reply, also the function code, and may write an exception reply. */
static enum omnimodbus_result serve_other_function(struct exchange *exchange)
{
	uint8_t function = exchange->request[0];
	uint8_t *reply = exchange->reply;
	size_t length;

	memset(reply, 0, OMNIMODBUS_PDU_MAX);
	length = exchange->callbacks->other_function(exchange->access, exchange->request,
						     exchange->request_length, reply,
						     OMNIMODBUS_PDU_MAX);
	if (length == 0U) {
		return OMNIMODBUS_ILLEGAL_FUNCTION;
	}
	if (length == EXCEPTION_REPLY_LENGTH &&
	    reply[0] == (function | OMNIMODBUS_EXCEPTION_FLAG) && reply[1] != 0U) {
		return callback_result(reply[1]);
	}
	if (length > OMNIMODBUS_PDU_MAX || reply[0] != function) {
		return OMNIMODBUS_SERVER_DEVICE_FAILURE;
	}
	exchange->reply_length = length;
	return OMNIMODBUS_OK;
}

/* Whether the caller set every callback that the function code needs. */
static bool has_callbacks(const struct omnimodbus_server_callbacks *callbacks, uint8_t function)
{
	switch (function) {
	case OMNIMODBUS_READ_COILS:
	case OMNIMODBUS_READ_DISCRETE_INPUTS:
		return callbacks->read_bits != NULL;
	case OMNIMODBUS_READ_HOLDING_REGISTERS:
	case OMNIMODBUS_READ_INPUT_REGISTERS:
		return callbacks->read_registers != NULL;
	case OMNIMODBUS_WRITE_SINGLE_COIL:
	case OMNIMODBUS_WRITE_MULTIPLE_COILS:
		return callbacks->write_coils != NULL;
	case OMNIMODBUS_WRITE_SINGLE_REGISTER:
	case OMNIMODBUS_WRITE_MULTIPLE_REGISTERS:
		return callbacks->write_registers != NULL;
	case OMNIMODBUS_REPORT_SERVER_ID:
		return callbacks->report_server_id != NULL;
	case OMNIMODBUS_MASK_WRITE_REGISTER:
	case OMNIMODBUS_READ_WRITE_REGISTERS:
		return callbacks->read_registers != NULL && callbacks->write_registers != NULL;
	default:
		/* APS 4.1: 0 is not valid, and the codes with the flag are those of exceptions. */
		return function != 0U && (function & OMNIMODBUS_EXCEPTION_FLAG) == 0U &&
		       callbacks->other_function != NULL;
	}
}

static enum omnimodbus_result serve(struct exchange *exchange)
{
	if (!has_callbacks(exchange->callbacks, exchange->request[0])) {
		return OMNIMODBUS_ILLEGAL_FUNCTION;
	}
	switch (exchange->request[0]) {
	case OMNIMODBUS_READ_COILS:
		return serve_read_bits(exchange, OMNIMODBUS_COILS);
	case OMNIMODBUS_READ_DISCRETE_INPUTS:
		return serve_read_bits(exchange, OMNIMODBUS_DISCRETE_INPUTS);
	case OMNIMODBUS_READ_HOLDING_REGISTERS:
		return serve_read_registers(exchange, OMNIMODBUS_HOLDING_REGISTERS);
	case OMNIMODBUS_READ_INPUT_REGISTERS:
		return serve_read_registers(exchange, OMNIMODBUS_INPUT_REGISTERS);
	case OMNIMODBUS_WRITE_SINGLE_COIL:
		return serve_write_single_coil(exchange);
	case OMNIMODBUS_WRITE_SINGLE_REGISTER:
		return serve_write_single_register(exchange);
	case OMNIMODBUS_WRITE_MULTIPLE_COILS:
		return serve_write_coils(exchange);
	case OMNIMODBUS_WRITE_MULTIPLE_REGISTERS:
		return serve_write_registers(exchange);
	case OMNIMODBUS_REPORT_SERVER_ID:
		return serve_report_server_id(exchange);
	case OMNIMODBUS_MASK_WRITE_REGISTER:
		return serve_mask_write_register(exchange);
	case OMNIMODBUS_READ_WRITE_REGISTERS:
		return serve_read_write_registers(exchange);
	default:
		return serve_other_function(exchange);
	}
}

size_t omnimodbus_server_reply(const struct omnimodbus_server_callbacks *callbacks,
			       const struct omnimodbus_access *access, const uint8_t *request,
			       size_t request_length, uint8_t *reply, size_t reply_size)
{
	struct exchange exchange = {
		.callbacks = callbacks,
		.access = access,
		.request = request,
		.request_length = request_length,
		.reply = reply,
	};
	enum omnimodbus_result result;

	if (request_length == 0U || reply_size < OMNIMODBUS_PDU_MAX) {
		return 0U;
	}
	result = serve(&exchange);
	if (result != OMNIMODBUS_OK) {
		reply[0] = (uint8_t)(request[0] | OMNIMODBUS_EXCEPTION_FLAG);
		reply[1] = (uint8_t)result;
		return EXCEPTION_REPLY_LENGTH;
	}
	reply[0] = request[0];
	return exchange.reply_length;
}
