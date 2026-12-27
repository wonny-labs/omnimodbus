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

#define OMNIMODBUS_PDU_MAX 253U
/* Set in the function code of an exception reply (APS 7). */
#define OMNIMODBUS_EXCEPTION_FLAG 0x80U

/* Quantities of one request (APS 6.1 to 6.4, 6.11, 6.12, 6.17). Code 23 has a limit of its own for
 * the registers that it writes; it reads up to OMNIMODBUS_READ_REGISTERS_MAX. */
#define OMNIMODBUS_READ_BITS_MAX                  2000U
#define OMNIMODBUS_WRITE_BITS_MAX                 1968U
#define OMNIMODBUS_READ_REGISTERS_MAX             125U
#define OMNIMODBUS_WRITE_REGISTERS_MAX            123U
#define OMNIMODBUS_WRITE_READ_REGISTERS_WRITE_MAX 121U

#define OMNIMODBUS_BITS_TO_BYTES(quantity) (((size_t)(quantity) + 7U) / 8U)

enum omnimodbus_function {
	OMNIMODBUS_READ_COILS = 0x01,
	OMNIMODBUS_READ_DISCRETE_INPUTS = 0x02,
	OMNIMODBUS_READ_HOLDING_REGISTERS = 0x03,
	OMNIMODBUS_READ_INPUT_REGISTERS = 0x04,
	OMNIMODBUS_WRITE_SINGLE_COIL = 0x05,
	OMNIMODBUS_WRITE_SINGLE_REGISTER = 0x06,
	OMNIMODBUS_WRITE_MULTIPLE_COILS = 0x0F,
	OMNIMODBUS_WRITE_MULTIPLE_REGISTERS = 0x10,
	OMNIMODBUS_REPORT_SERVER_ID = 0x11,
	OMNIMODBUS_MASK_WRITE_REGISTER = 0x16,
	OMNIMODBUS_WRITE_READ_REGISTERS = 0x17,
};

/* The result of a call. Applications may store these values, so they are fixed.
 *
 * An exception code of a server is a result as it is, from 1 to 0xFF. A code that APS 7 does not
 * define has no name here; some devices use such codes. An exception code is one byte on the line,
 * so the errors that this library finds start above one byte and never equal one. Do not store a
 * result in 8 bits. */
enum omnimodbus_result {
	OMNIMODBUS_OK = 0x00,
	OMNIMODBUS_ILLEGAL_FUNCTION = 0x01,
	OMNIMODBUS_ILLEGAL_DATA_ADDRESS = 0x02,
	OMNIMODBUS_ILLEGAL_DATA_VALUE = 0x03,
	OMNIMODBUS_SERVER_DEVICE_FAILURE = 0x04,
	OMNIMODBUS_ACKNOWLEDGE = 0x05,
	OMNIMODBUS_SERVER_DEVICE_BUSY = 0x06,
	OMNIMODBUS_MEMORY_PARITY_ERROR = 0x08,
	OMNIMODBUS_GATEWAY_PATH_UNAVAILABLE = 0x0A,
	OMNIMODBUS_GATEWAY_TARGET_FAILED = 0x0B,
	/* The length or contents do not fit the request, or are too short for a frame. */
	OMNIMODBUS_ERROR_MALFORMED = 0x100,
	/* The reply has the function code of another request. */
	OMNIMODBUS_ERROR_FUNCTION_MISMATCH = 0x101,
	/* TCP: the protocol identifier is not 0. */
	OMNIMODBUS_ERROR_PROTOCOL_ID = 0x102,
	/* TCP: the length field is not 2 to 254. */
	OMNIMODBUS_ERROR_LENGTH_FIELD = 0x103,
	/* Serial line: longer than a frame can be. */
	OMNIMODBUS_ERROR_FRAME_TOO_LONG = 0x104,
	/* Serial line: the CRC does not match. */
	OMNIMODBUS_ERROR_CHECKSUM = 0x105,
	/* Serial line: the frame is not from the unit of the request, or not for this unit. */
	OMNIMODBUS_ERROR_UNIT_MISMATCH = 0x106,
	/* A time limit has passed. */
	OMNIMODBUS_ERROR_TIMEOUT = 0x107,
	/* The peer closed the connection, or there is none any more. */
	OMNIMODBUS_ERROR_CLOSED = 0x108,
	/* A system call failed. */
	OMNIMODBUS_ERROR_SYSTEM = 0x109,
	/* The call itself is wrong, and nothing was sent. */
	OMNIMODBUS_ERROR_ARGUMENT = 0x10A,
	/* A request is still open. */
	OMNIMODBUS_ERROR_BUSY = 0x10B,
	/* The driver cannot do this. */
	OMNIMODBUS_ERROR_NOT_SUPPORTED = 0x10C,
	/* The host name was not found. */
	OMNIMODBUS_ERROR_HOST = 0x10D,
	/* Serial line: parity, framing, overrun or a wrong echo. */
	OMNIMODBUS_ERROR_LINE = 0x10E,
	/* Not finished yet, and not an error. */
	OMNIMODBUS_PENDING = 0x200,
};

/* A short English text for a result, for a log or a message. Never NULL: a value that is no result
 * gives "unknown result". The words may change in a later release; compare results, not texts. */
const char *omnimodbus_result_text(enum omnimodbus_result result);

/* The functions omnimodbus_request_*() build a request PDU and return its length, or 0 when the
 * function code does not fit the call, the quantity or address range is not valid, or the PDU does
 * not fit into size. The bits or registers to write must not overlap the PDU. */

/* Codes 1 to 4. */
size_t omnimodbus_request_read(uint8_t *pdu, size_t size, uint8_t function, uint16_t address,
			       uint16_t quantity);

/* Codes 5 (quantity 1) and 15. */
size_t omnimodbus_request_write_coils(uint8_t *pdu, size_t size, uint8_t function, uint16_t address,
				      uint16_t quantity, const uint8_t *bits);

/* Codes 6 (quantity 1) and 16. */
size_t omnimodbus_request_write_registers(uint8_t *pdu, size_t size, uint8_t function,
					  uint16_t address, uint16_t quantity,
					  const uint16_t *registers);

/* Code 17. */
size_t omnimodbus_request_report_server_id(uint8_t *pdu, size_t size);

/* Code 22. The server keeps the bits of the register that are set in and_mask and takes the others
 * from or_mask: (register AND and_mask) OR (or_mask AND NOT and_mask). */
size_t omnimodbus_request_mask_write_register(uint8_t *pdu, size_t size, uint16_t address,
					      uint16_t and_mask, uint16_t or_mask);

/* Code 23. The server writes first and then reads. The write takes 1 to
 * OMNIMODBUS_WRITE_READ_REGISTERS_WRITE_MAX registers, the read 1 to OMNIMODBUS_READ_REGISTERS_MAX. */
size_t omnimodbus_request_write_read_registers(uint8_t *pdu, size_t size, uint16_t write_address,
					       uint16_t write_quantity, const uint16_t *registers,
					       uint16_t read_address, uint16_t read_quantity);

/* Checks a reply PDU against the request PDU that was sent, one that omnimodbus_request_*() built.
 *
 * For a successful read (codes 1 to 4, 17 and 23), *data points to the values inside the reply;
 * otherwise it is NULL. They are exactly as many as the request asks for. For code 17, they are the
 * reply_length - 2 bytes, at least 1, of the server ID, the run indicator and any additional data;
 * how they divide depends on the device (APS 6.13). Copy coils with omnimodbus_copy_bits(), because
 * a device may set the unused bits. An exception reply returns its exception code. */
enum omnimodbus_result omnimodbus_reply_check(const uint8_t *request, size_t request_length,
					      const uint8_t *reply, size_t reply_length,
					      const uint8_t **data);

/* Copies quantity bits and clears the unused bits of the last byte. The quantity may be 65536. */
void omnimodbus_copy_bits(uint8_t *to, const uint8_t *from, size_t quantity);

/* Reads registers from the byte order of a PDU. */
void omnimodbus_get_registers(uint16_t *registers, const uint8_t *data, size_t quantity);

enum omnimodbus_table {
	OMNIMODBUS_COILS,
	OMNIMODBUS_DISCRETE_INPUTS,
	OMNIMODBUS_HOLDING_REGISTERS,
	OMNIMODBUS_INPUT_REGISTERS,
};

/* The address of a TCP client. */
struct omnimodbus_address {
	uint8_t family;    /* 4 or 6 */
	uint8_t bytes[16]; /* network byte order; 4 are used for IPv4 */
	uint16_t port;
	uint32_t scope; /* interface of an IPv6 link-local address, else 0 */
};

/* Who asks for data, for the callbacks of a server. Members may be added at the end in a later
 * release, so initialise it with zeros and by member name. */
struct omnimodbus_access {
	void *context; /* of the application */
	uint8_t unit;  /* from the frame of the request; 0 is a broadcast on a serial line */
	const struct omnimodbus_address *peer; /* NULL on a serial line */
};

/* The data of a server. Each callback gets the omnimodbus_access that the caller gave to
 * omnimodbus_server_reply(). Each call has a quantity of at least 1, stays inside the quantities
 * above and inside the addresses 0 to 65535. A caller whose table has fewer addresses refuses the
 * others itself.
 *
 * A callback may be NULL. The client then gets exception 1 (illegal function) for every function
 * code that needs it: read_bits for codes 1 and 2, read_registers for 3 and 4, write_coils for 5
 * and 15, write_registers for 6 and 16, report_server_id for 17, both read_registers and
 * write_registers for 22 and 23, and other_function for every code that is not in this list.
 *
 * The read and write callbacks return a result:
 *   OMNIMODBUS_OK    the access is done; a read has filled the whole buffer
 *   1 to 0x0B        the client gets this exception as it is, also 7 and 9, which APS 7 does not
 *                    define; a read buffer is ignored
 *   any other        the client gets exception 4 (server device failure), also for an error of this
 *                    library, such as that of a client that the callback uses
 * A write callback that does not return OMNIMODBUS_OK must not have stored any part of this write.
 * There is one exception: a callback that hands the write on to a device with a client of its own,
 * and gets a result that leaves open whether the device carried it out, such as
 * OMNIMODBUS_ERROR_TIMEOUT, returns OMNIMODBUS_GATEWAY_TARGET_FAILED. client.h says which results do
 * so.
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
struct omnimodbus_server_callbacks {
	enum omnimodbus_result (*read_bits)(const struct omnimodbus_access *access,
					    enum omnimodbus_table table, uint16_t address,
					    uint16_t quantity, uint8_t *bits);
	enum omnimodbus_result (*read_registers)(const struct omnimodbus_access *access,
						 enum omnimodbus_table table, uint16_t address,
						 uint16_t quantity, uint16_t *registers);
	enum omnimodbus_result (*write_coils)(const struct omnimodbus_access *access,
					      uint16_t address, uint16_t quantity,
					      const uint8_t *bits);
	enum omnimodbus_result (*write_registers)(const struct omnimodbus_access *access,
						  uint16_t address, uint16_t quantity,
						  const uint16_t *registers);
	/* Writes the server ID, the run indicator (0x00 or 0xFF) and any additional data (APS 6.13)
	 * and returns their length, 1 to size; any other length gives exception 4. */
	size_t (*report_server_id)(const struct omnimodbus_access *access, uint8_t *data,
				   size_t size);
	/* Serves the function codes from 1 to 0x7F that are not in the list above. It gets the
	 * whole request PDU, checks its length itself, writes the whole reply PDU, which starts
	 * with the function code, and returns its length, or 0 for exception 1. To refuse with
	 * another exception, it writes the function code with OMNIMODBUS_EXCEPTION_FLAG and an
	 * exception code from 1 to 0x0B, and returns 2. The client gets exception 4 for any other
	 * exception code, and for a reply that is longer than reply_size or has another function
	 * code. */
	size_t (*other_function)(const struct omnimodbus_access *access, const uint8_t *request,
				 size_t request_length, uint8_t *reply, size_t reply_size);
};

/* Carries out one request PDU and returns the length of the reply PDU, which may be an exception
 * reply. Returns 0, without a data access, for an empty request, which has no function code to
 * answer, and for a reply buffer smaller than OMNIMODBUS_PDU_MAX. The buffers must not overlap.
 *
 * Codes 22 and 23 read and write in several callbacks: a caller whose tables have other users holds
 * its lock during the whole call, which never waits. */
size_t omnimodbus_server_reply(const struct omnimodbus_server_callbacks *callbacks,
			       const struct omnimodbus_access *access, const uint8_t *request,
			       size_t request_length, uint8_t *reply, size_t reply_size);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_PDU_H_ */
