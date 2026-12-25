/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modbus frames on a serial line in RTU mode, for the master and the slave: unit, PDU and CRC-16,
 * low byte first. "MODBUS over Serial Line V1.02", cited below as MSL, defines the format. The
 * caller measures the silence on the line, which ends a frame (MSL 2.5.1.1).
 *
 * Nothing here blocks, allocates or uses a serial port.
 */
#ifndef OMNIMODBUS_RTU_FRAME_H_
#define OMNIMODBUS_RTU_FRAME_H_

#include <stdbool.h>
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
/* The highest unit of the specification; the units 248 to 255 are reserved (MSL 2.2). */
#define OMB_RTU_UNIT_MAX  247U

/* Adds the unit and the CRC to a PDU that is already at offset OMB_RTU_HEADER_LENGTH of frame, so
 * that no copy is needed: the master's request, or the slave's reply with its own unit. Returns the
 * length of the frame, or 0 when the unit is above unit_max, a broadcast is not a write request
 * (codes 5, 6, 15 and 16), the PDU is empty or longer than OMB_PDU_MAX, or the frame does not fit
 * into size.
 *
 * unit_max is OMB_RTU_UNIT_MAX. Only for devices that use the reserved units against the
 * specification, it is a higher value, up to 255. */
size_t omb_rtu_frame_finish(uint8_t *frame, size_t size, uint8_t unit, uint8_t unit_max,
			    size_t pdu_length);

/* Finds the end of the first frame in the received bytes of a line. A slave needs this, because the
 * system may deliver frames in pieces, or a frame together with earlier traffic of other units,
 * without the silence between them. The function code gives the possible lengths, as a request, a
 * reply or an exception, and the frame is the shortest of them with a good CRC.
 *
 * paused says that the line was silent after the last of these bytes, for longer than the system
 * can delay a piece of a frame.
 *
 * OMB_OK: the first *frame_length bytes are a frame. Any bytes behind it belong to the next one.
 * OMB_PENDING: more bytes or a pause decide. Never with paused, unless length is 0.
 * OMB_ERROR_CHECKSUM: the bytes are damaged, or do not begin at the start of a frame.
 * OMB_ERROR_MALFORMED: the pause came inside a frame.
 * OMB_ERROR_FRAME_TOO_LONG: more bytes than a frame can have.
 *
 * *frame_length is 0 unless the result is OMB_OK. After an error, nobody knows where the next
 * frame starts: drop all bytes up to the next pause, also those that are still to come. Do not look
 * for a good frame further behind: one in 65536 places passes the CRC by chance, and the result
 * could be a write that nobody sent.
 *
 * The library knows the lengths of all public function codes (APS 5.1), also of those that
 * omb_server_reply() does not serve, with two exceptions: 43/13, and code 8, sub-function 0, unless
 * it has 2 bytes of data. A frame of one of these, or of a code that is not public, ends only at a
 * pause, and all bytes up to there must be this one frame. If a request came right behind it, both
 * are lost, and the master must repeat the request. */
enum omb_result omb_rtu_next_frame(const uint8_t *data, size_t length, bool paused,
				   size_t *frame_length);

/* Master: checks a received frame against the unit of the request. *pdu and *pdu_length give the
 * PDU for OMB_OK, and NULL and 0 otherwise.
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

/* Slave: checks a received frame against the unit of this slave. *pdu and *pdu_length give the
 * request for omb_server_reply() for OMB_OK, and NULL and 0 otherwise. The results are those of
 * omb_rtu_reply_check(); a slave sends nothing for any of them but OMB_OK.
 *
 * A broadcast write (codes 5, 6, 15 and 16) is for every slave and gives OMB_OK too. Then frame[0]
 * is OMB_RTU_BROADCAST: carry it out and discard the reply. Any other broadcast gives
 * OMB_ERROR_UNIT_MISMATCH. With the unit OMB_RTU_BROADCAST, only broadcasts pass.
 *
 * On a line with several slaves, a reply of another slave has that slave's unit, so it never
 * passes. The echo of the own reply does: discard it. */
enum omb_result omb_rtu_request_check(const uint8_t *frame, size_t length, uint8_t unit,
				      const uint8_t **pdu, size_t *pdu_length);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_RTU_FRAME_H_ */
