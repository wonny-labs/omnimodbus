/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modbus frames on a serial line in RTU (Remote Terminal Unit) mode, for the master and the slave:
 * unit, PDU (protocol data unit) and CRC-16 (cyclic redundancy check), low byte first. "MODBUS over
 * Serial Line V1.02", cited below as MSL, defines the format. The caller measures the silence on the
 * line, which ends a frame (MSL 2.5.1.1).
 *
 * Nothing here blocks, allocates or uses a serial port.
 */
#ifndef OMB_RTU_FRAME_H_
#define OMB_RTU_FRAME_H_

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
#define OMB_RTU_FRAME_MAX                                                                          \
	(OMB_RTU_HEADER_LENGTH + OMB_PDU_MAX + OMB_RTU_CRC_LENGTH)

/* Every device carries out a broadcast and none replies (MSL 2.1), so do not wait for a reply. */
#define OMB_RTU_BROADCAST 0U
/* The highest unit of the specification; the units 248 to 255 are reserved (MSL 2.2). */
#define OMB_RTU_UNIT_MAX 247U

/**
 * @brief Adds the unit and the CRC to a PDU that is already at offset
 * OMB_RTU_HEADER_LENGTH of frame: the master's request, or the slave's reply with its own unit.
 *
 * No copy of the PDU is needed.
 *
 * @param frame       Holds the PDU and gets the frame.
 * @param size        The room in frame.
 * @param unit        The unit of the frame.
 * @param unit_max    OMB_RTU_UNIT_MAX. Only for devices that use the reserved units against the
 *                    specification, it is a higher value, up to 255.
 * @param pdu_length  The length of the PDU.
 * @return The length of the frame, or 0 when the unit is above unit_max, a broadcast is not a write
 * request (codes 5, 6, 15 and 16), the PDU is empty or longer than OMB_PDU_MAX, or the frame does not
 * fit into size.
 */
size_t omb_rtu_frame_finish(uint8_t *frame, size_t size, uint8_t unit, uint8_t unit_max,
			    size_t pdu_length);

/**
 * @brief Master: checks a received frame against the unit of the request.
 *
 * After OMB_ERROR_FRAME_TOO_LONG, OMB_ERROR_MALFORMED or OMB_ERROR_CHECKSUM, and also when
 * omb_pdu_reply_check() then returns OMB_ERROR_FUNCTION_MISMATCH or OMB_ERROR_MALFORMED, send nothing
 * until the response time-out of the failed request has passed; until then, the caller may go on
 * waiting for its reply. The bytes may have come before the reply, and RTU has no transaction
 * identifier: the reply that comes after a new request would pass for the reply to that one. MSL
 * 2.4.1 allows a retry without this wait.
 *
 * Discard received bytes before sending, and any echo of the own bytes: nothing in a late read reply
 * tells it apart, and the echo of a single write equals its reply.
 *
 * @param frame       The received frame.
 * @param length      Its length.
 * @param unit        The unit of the request.
 * @param pdu         Gets the PDU for OMB_OK, and NULL otherwise.
 * @param pdu_length  Gets its length for OMB_OK, and 0 otherwise.
 * @return OMB_OK; or:
 *
 * OMB_ERROR_FRAME_TOO_LONG: longer than OMB_RTU_FRAME_MAX.
 *
 * OMB_ERROR_MALFORMED: too short for a frame.
 *
 * OMB_ERROR_CHECKSUM: damaged on the line.
 *
 * OMB_ERROR_UNIT_MISMATCH: from another unit, or any reply to a broadcast. The wait goes on (MSL
 * 2.4.1); report this code if no valid reply follows.
 */
enum omb_result omb_rtu_reply_check(const uint8_t *frame, size_t length, uint8_t unit,
				    const uint8_t **pdu, size_t *pdu_length);

/* From omb_rtu_reply_missing(): only a pause on the line ends this reply. */
#define OMB_RTU_LENGTH_UNKNOWN SIZE_MAX

/**
 * @brief Master: how many bytes the reply still needs, at least.
 *
 * A master that never receives more than this takes no byte of what follows.
 *
 * The length follows from the function code and from the byte count in the reply (APS 6 and 7). It is
 * OMB_RTU_LENGTH_UNKNOWN for a code that is not public, for 43/13 and for code 8, sub-function 0. If
 * the line pauses earlier than the reply ends, the reply is damaged.
 *
 * @param frame   The bytes of the reply that have come.
 * @param length  Their number; the result is 5 at the start.
 * @return The number of bytes, or OMB_RTU_LENGTH_UNKNOWN. 0: the reply is whole, or its length is not
 * possible; omb_rtu_reply_check() tells which.
 */
size_t omb_rtu_reply_missing(const uint8_t *frame, size_t length);

/* How long the line has been silent after the last received byte. */
enum omb_rtu_line {
	OMB_RTU_ACTIVE, /* shorter than the others, or not known */
	OMB_RTU_SILENT, /* 3.5 characters, which end a frame (MSL 2.5.1.1) */
	OMB_RTU_PAUSED, /* also longer than the system can delay a piece of a frame */
};

/* A request for a slave. */
struct omb_rtu_request {
	uint8_t unit; /* of this slave, or OMB_RTU_BROADCAST: carry it out and send no reply */
	const uint8_t *pdu; /* inside the received bytes */
	size_t pdu_length;
};

/**
 * @brief Slave: finds the request for this unit in the received bytes of a line.
 *
 * The system may deliver a frame in pieces, or together with earlier traffic of other units, and hide
 * the silence between them. So this function finds the end of each frame from its function code and
 * its CRC.
 *
 * Call it after each receive, with all bytes that are not used up, and again when the line gets
 * OMB_RTU_SILENT and OMB_RTU_PAUSED, before any later byte. If the system does not delay bytes, or a
 * slower reply does no harm, leave out OMB_RTU_SILENT.
 *
 * After an error, all bytes are used up. If the line was OMB_RTU_PAUSED, the next byte starts a new
 * frame. If not, nobody knows where the next frame starts: drop everything that arrives before the
 * next pause.
 *
 * Bytes inside another frame can look like a request, even like a write. Three rules keep them from
 * being carried out:
 *   - A frame does not end while a longer one is possible for its function code, as a request or as a
 *     reply. The longest one with a good CRC counts.
 *   - A request counts only when the line is silent behind it. If more bytes follow, it is dropped:
 *     its master has moved on. This also holds for a broadcast, which no master repeats. So call this
 *     function within the time that the master waits after a broadcast (MSL 2.4.1: 100 to 200 ms).
 *   - After an error, nothing counts before the next pause.
 * What remains is a line that pauses inside a frame, and a damaged frame. The bytes from its start,
 * or from the last pause, are then carried out if they are whole frames up to a pause, or up to a
 * silence when the last one cannot be longer.
 *
 * The library knows the lengths of all public function codes (APS 5.1), except 43/13 and code 8,
 * sub-function 0, whose data have any length. A frame of these two, or of a code that is not public,
 * ends only at a pause, and all bytes before it must be this one frame. If a request came right
 * behind it, both are lost, and the master must repeat the request.
 *
 * Discard the echo of the own reply: for codes 5, 6 and 22 it equals the request.
 *
 * @param data     The received bytes that are not used up.
 * @param length   Their number.
 * @param line     How long the line has been silent.
 * @param unit     The unit of this slave.
 * @param used     Gets the number of bytes to remove from the front, after the request is carried
 *                 out. A buffer of 8 bytes more than OMB_RTU_FRAME_MAX always has free space after
 *                 that.
 * @param request  Gets the request for OMB_OK.
 * @return
 * OMB_OK: *request is for this unit, or is a broadcast write (codes 5, 6, 15 and 16). Never with
 * OMB_RTU_ACTIVE.
 *
 * OMB_PENDING: no request yet. With OMB_RTU_PAUSED, there was none and all bytes are used up.
 *
 * OMB_ERROR_CHECKSUM: the bytes are damaged, or do not begin at the start of a frame.
 *
 * OMB_ERROR_MALFORMED: the pause came inside a frame.
 *
 * OMB_ERROR_FRAME_TOO_LONG: more bytes than a frame can have.
 */
enum omb_result omb_rtu_next_request(const uint8_t *data, size_t length,
				     enum omb_rtu_line line, uint8_t unit,
				     size_t *used,
				     struct omb_rtu_request *request);

#ifdef __cplusplus
}
#endif

#endif /* OMB_RTU_FRAME_H_ */
