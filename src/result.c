/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Texts for results.
 */
#include <omnimodbus/pdu.h>

const char *omnimodbus_result_text(enum omnimodbus_result result)
{
	/* No default, so that the compiler warns about a result without a text. */
	switch (result) {
	case OMNIMODBUS_OK:
		return "success";
	case OMNIMODBUS_ILLEGAL_FUNCTION:
		return "exception 1: illegal function";
	case OMNIMODBUS_ILLEGAL_DATA_ADDRESS:
		return "exception 2: illegal data address";
	case OMNIMODBUS_ILLEGAL_DATA_VALUE:
		return "exception 3: illegal data value";
	case OMNIMODBUS_SERVER_DEVICE_FAILURE:
		return "exception 4: server device failure";
	case OMNIMODBUS_ACKNOWLEDGE:
		return "exception 5: acknowledge, the server needs more time";
	case OMNIMODBUS_SERVER_DEVICE_BUSY:
		return "exception 6: server device busy";
	case OMNIMODBUS_MEMORY_PARITY_ERROR:
		return "exception 8: memory parity error";
	case OMNIMODBUS_GATEWAY_PATH_UNAVAILABLE:
		return "exception 10: gateway path unavailable";
	case OMNIMODBUS_GATEWAY_TARGET_FAILED:
		return "exception 11: gateway target device failed to respond";
	case OMNIMODBUS_ERROR_MALFORMED:
		return "malformed message";
	case OMNIMODBUS_ERROR_FUNCTION_MISMATCH:
		return "reply with another function code";
	case OMNIMODBUS_ERROR_PROTOCOL_ID:
		return "TCP header with a wrong protocol identifier";
	case OMNIMODBUS_ERROR_LENGTH_FIELD:
		return "TCP header with a wrong length";
	case OMNIMODBUS_ERROR_FRAME_TOO_LONG:
		return "frame too long";
	case OMNIMODBUS_ERROR_CHECKSUM:
		return "wrong checksum";
	case OMNIMODBUS_ERROR_UNIT_MISMATCH:
		return "frame of another unit";
	case OMNIMODBUS_ERROR_TIMEOUT:
		return "time limit passed";
	case OMNIMODBUS_ERROR_CLOSED:
		return "connection closed";
	case OMNIMODBUS_ERROR_SYSTEM:
		return "system error";
	case OMNIMODBUS_ERROR_ARGUMENT:
		return "wrong argument";
	case OMNIMODBUS_ERROR_BUSY:
		return "a request is still open";
	case OMNIMODBUS_ERROR_NOT_SUPPORTED:
		return "not supported by the driver";
	case OMNIMODBUS_ERROR_HOST:
		return "host name not found";
	case OMNIMODBUS_ERROR_LINE:
		return "error on the serial line";
	case OMNIMODBUS_PENDING:
		return "not finished yet";
	}
	/* APS 7 does not define the other codes that fit into the byte of an exception. */
	return (unsigned int)result <= UINT8_MAX ? "exception that the specification does not define"
						 : "unknown result";
}
