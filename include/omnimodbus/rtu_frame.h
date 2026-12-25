/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modbus frames on a serial line in RTU mode, for the master: unit, PDU and CRC-16, low byte
 * first. "MODBUS over Serial Line V1.02", cited below as MSL, defines the format. The caller finds
 * the end of a frame, by the silence on the line (MSL 2.5.1.1).
 *
 * Nothing here blocks, allocates or uses a serial port.
 */
#ifndef OMNIMODBUS_RTU_FRAME_H_
#define OMNIMODBUS_RTU_FRAME_H_

#include <stddef.h>
#include <stdint.h>

#include <omnimodbus/pdu.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Also the offset of the PDU in a frame. */
#define OMB_RTU_HEADER_LENGTH 1U
#define OMB_RTU_CRC_LENGTH    2U
#define OMB_RTU_FRAME_MAX     (OMB_RTU_HEADER_LENGTH + OMB_PDU_MAX + OMB_RTU_CRC_LENGTH)

/* Every device carries out a broadcast and none replies (MSL 2.1), so do not wait for a reply. */
#define OMB_RTU_BROADCAST 0U
/* The units 248 to 255 are reserved (MSL 2.2). */
#define OMB_RTU_UNIT_MAX  247U

/* Adds the unit and the CRC to a request PDU that is already at offset OMB_RTU_HEADER_LENGTH of
 * frame, so that no copy is needed. Returns the length of the frame, or 0 when the unit is
 * reserved, a broadcast is not a write request (codes 5, 6, 15 and 16), the PDU is empty or longer
 * than OMB_PDU_MAX, or the frame does not fit into size. */
size_t omb_rtu_frame_finish(uint8_t *frame, size_t size, uint8_t unit, size_t pdu_length);

/* Checks a received frame against the unit of the request. *pdu and *pdu_length give the PDU for
 * OMB_OK, and NULL and 0 otherwise.
 *
 * OMB_ERROR_FRAME_TOO_LONG: longer than OMB_RTU_FRAME_MAX.
 * OMB_ERROR_MALFORMED: too short for a frame.
 * OMB_ERROR_CHECKSUM: damaged on the line.
 * OMB_ERROR_UNIT_MISMATCH: from another unit, or any reply to a broadcast. The wait goes on
 * (MSL 2.4.1); report this code if no valid reply follows.
 *
 * After OMB_ERROR_FRAME_TOO_LONG, OMB_ERROR_MALFORMED or OMB_ERROR_CHECKSUM, and also when
 * omb_reply_check() then returns OMB_ERROR_FUNCTION_MISMATCH or OMB_ERROR_MALFORMED, send
 * nothing until the response time-out of the failed request has passed; until then, the caller may
 * go on waiting for its reply. The bytes may have come before the reply, and RTU has no transaction
 * identifier: the reply that comes after a new request would pass for the reply to that one. MSL
 * 2.4.1 allows a retry without this wait.
 *
 * Discard received bytes before sending, and any echo of the own bytes: nothing in a late read
 * reply tells it apart, and the echo of a single write equals its reply. */
enum omb_result omb_rtu_reply_check(const uint8_t *frame, size_t length, uint8_t unit,
				    const uint8_t **pdu, size_t *pdu_length);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_RTU_FRAME_H_ */
