/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The Modbus protocol data unit (PDU): the client builds requests and checks replies, the server
 * answers requests. "MODBUS Application Protocol Specification V1.1b3", cited below as APS,
 * defines the format.
 *
 * Nothing here blocks, allocates or keeps state, so it may run in any thread. Bits are packed with
 * the lowest address in bit 0 of the first byte; registers are in the byte order of the CPU.
 */
#ifndef OMNIMODBUS_PDU_H_
#define OMNIMODBUS_PDU_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OMB_PDU_MAX        253U
/* Set in the function code of an exception reply (APS 7). */
#define OMB_EXCEPTION_FLAG 0x80U

/* Quantities of one request (APS 6.1 to 6.4, 6.11, 6.12, 6.17). */
#define OMB_READ_BITS_MAX            2000U
#define OMB_WRITE_BITS_MAX           1968U
#define OMB_READ_REGISTERS_MAX       125U
#define OMB_WRITE_REGISTERS_MAX      123U
#define OMB_READ_WRITE_REGISTERS_MAX 121U

#define OMB_BITS_TO_BYTES(quantity) (((size_t)(quantity) + 7U) / 8U)

enum omb_function {
	OMB_READ_COILS = 0x01,
	OMB_READ_DISCRETE_INPUTS = 0x02,
	OMB_READ_HOLDING_REGISTERS = 0x03,
	OMB_READ_INPUT_REGISTERS = 0x04,
	OMB_WRITE_SINGLE_COIL = 0x05,
	OMB_WRITE_SINGLE_REGISTER = 0x06,
	OMB_WRITE_MULTIPLE_COILS = 0x0F,
	OMB_WRITE_MULTIPLE_REGISTERS = 0x10,
	OMB_REPORT_SERVER_ID = 0x11,
	OMB_MASK_WRITE_REGISTER = 0x16,
	OMB_READ_WRITE_REGISTERS = 0x17,
};

/* What a check of received bytes found. Applications may store these values, so they are fixed.
 *
 * An exception code of a server is a result as it is, from 1 to 0x0B, also those without a name
 * here. It is one byte on the line, so the errors that this library finds start above one byte and
 * never equal an exception code. Do not store a result in 8 bits. */
enum omb_result {
	OMB_OK = 0x00,
	OMB_ILLEGAL_FUNCTION = 0x01,
	OMB_ILLEGAL_DATA_ADDRESS = 0x02,
	OMB_ILLEGAL_DATA_VALUE = 0x03,
	OMB_SERVER_DEVICE_FAILURE = 0x04,
	/* The length or contents do not fit the request, or are too short for a frame. */
	OMB_ERROR_MALFORMED = 0x100,
	/* The reply has the function code of another request. */
	OMB_ERROR_FUNCTION_MISMATCH = 0x101,
	/* TCP: the protocol identifier is not 0. */
	OMB_ERROR_PROTOCOL_ID = 0x102,
	/* TCP: the length field is not 2 to 254. */
	OMB_ERROR_LENGTH_FIELD = 0x103,
	/* Serial line: longer than a frame can be. */
	OMB_ERROR_FRAME_TOO_LONG = 0x104,
	/* Serial line: the CRC does not match. */
	OMB_ERROR_CHECKSUM = 0x105,
	/* Serial line: the frame is not from the unit of the request. */
	OMB_ERROR_UNIT_MISMATCH = 0x106,
};

/* The functions omb_request_*() build a request PDU and return its length, or 0 when the
 * function code does not fit the call, the quantity or address range is not valid, or the PDU does
 * not fit into size. */

/* Codes 1 to 4. */
size_t omb_request_read(uint8_t *pdu, size_t size, uint8_t function, uint16_t address,
			uint16_t quantity);

/* Codes 5 (quantity 1) and 15. */
size_t omb_request_write_coils(uint8_t *pdu, size_t size, uint8_t function, uint16_t address,
			       uint16_t quantity, const uint8_t *bits);

/* Codes 6 (quantity 1) and 16. */
size_t omb_request_write_registers(uint8_t *pdu, size_t size, uint8_t function, uint16_t address,
				   uint16_t quantity, const uint16_t *registers);

/* Checks a reply PDU against the request PDU that was sent, one that omb_request_*() built. For
 * a successful read, *data points to the values inside the reply, exactly as many as the request
 * asks for; otherwise it is NULL. Copy coils with omb_copy_bits(), because a device may set the
 * unused bits. An exception reply returns its exception code. */
enum omb_result omb_reply_check(const uint8_t *request, size_t request_length,
				const uint8_t *reply, size_t reply_length,
				const uint8_t **data);

/* Copies quantity bits and clears the unused bits of the last byte. The quantity may be 65536. */
void omb_copy_bits(uint8_t *to, const uint8_t *from, size_t quantity);

/* Reads registers from the byte order of a PDU. */
void omb_get_registers(uint16_t *registers, const uint8_t *data, size_t quantity);

enum omb_table {
	OMB_COILS,
	OMB_DISCRETE_INPUTS,
	OMB_HOLDING_REGISTERS,
	OMB_INPUT_REGISTERS,
};

/* The data of a server. Each call has a quantity of at least 1, stays inside the quantities above
 * and inside the addresses 0 to 65535. A caller whose table has fewer addresses refuses the others
 * itself.
 *
 * A callback may be NULL. The client then gets exception 1 (illegal function) for every function
 * code that needs it: read_bits for codes 1 and 2, read_registers for 3 and 4, write_coils for 5
 * and 15, write_registers for 6 and 16, report_server_id for 17, and both read_registers and
 * write_registers for 22 and 23.
 *
 * The read and write callbacks return a Modbus exception code:
 *   0            the access is done; a read has filled the whole buffer
 *   1 to 0x0B    the client gets this exception as it is, also 7 and 9, which APS 7 does not
 *                define; a read buffer is ignored
 *   any other    the client gets exception 4 (server device failure)
 * A write callback that returns another value than 0 must not have stored any part of this write.
 * The data may still change for another reason, such as the first read of code 23.
 *
 * Code 22 reads, then writes. Code 23 reads, writes and reads again: the first read shows before
 * the write that the read is allowed (APS 6.17, figure 27), and its values are discarded. So a
 * refused read leaves the registers unwritten. Only when the second read of code 23 is refused
 * after a good first one, the write stays although the client gets an exception. A read callback
 * that changes data, such as a counter that it clears, does so in both reads, and the client does
 * not get the value that the first read cleared. Do not serve such data with code 23.
 *
 * The unused bits of the last byte are zero in write_coils and are ignored in read_bits. */
struct omb_server_callbacks {
	uint8_t (*read_bits)(void *context, enum omb_table table, uint16_t address,
			     uint16_t quantity, uint8_t *bits);
	uint8_t (*read_registers)(void *context, enum omb_table table, uint16_t address,
				  uint16_t quantity, uint16_t *registers);
	uint8_t (*write_coils)(void *context, uint16_t address, uint16_t quantity,
			       const uint8_t *bits);
	uint8_t (*write_registers)(void *context, uint16_t address, uint16_t quantity,
				   const uint16_t *registers);
	/* Writes the server ID, the run indicator (0x00 or 0xFF) and any additional data (APS 6.13)
	 * and returns their length, 1 to size; any other length gives exception 4. */
	size_t (*report_server_id)(void *context, uint8_t *data, size_t size);
};

/* Carries out one request PDU and returns the length of the reply PDU, which may be an exception
 * reply. Returns 0, without a data access, for an empty request, which has no function code to
 * answer, and for a reply buffer smaller than OMB_PDU_MAX. The buffers must not overlap.
 *
 * Codes 22 and 23 read and write in several callbacks: a caller whose tables have other users holds
 * its lock during the whole call, which never waits. */
size_t omb_server_reply(const struct omb_server_callbacks *callbacks, void *context,
			const uint8_t *request, size_t request_length, uint8_t *reply,
			size_t reply_size);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_PDU_H_ */
