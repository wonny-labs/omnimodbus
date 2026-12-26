/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modbus frames on TCP: the MBAP header and the PDU. "MODBUS Messaging on TCP/IP Implementation
 * Guide V1.0b", cited below as MTG, defines the format:
 *
 *   offset  size  field, high byte first
 *        0     2  transaction identifier
 *        2     2  protocol identifier, 0 for Modbus
 *        4     2  length of the unit identifier and the PDU: 2 to 254
 *        6     1  unit identifier
 *        7        PDU
 *
 * Nothing here blocks, allocates or uses a socket.
 */
#ifndef OMNIMODBUS_TCP_FRAME_H_
#define OMNIMODBUS_TCP_FRAME_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <omnimodbus/pdu.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Also the offset of the PDU in a frame. */
#define OMNIMODBUS_TCP_HEADER_LENGTH 7U
#define OMNIMODBUS_TCP_FRAME_MAX     (OMNIMODBUS_TCP_HEADER_LENGTH + OMNIMODBUS_PDU_MAX)

/* Writes the header before a PDU that is already at offset OMNIMODBUS_TCP_HEADER_LENGTH of frame,
 * so that no copy is needed. Returns the length of the frame, or 0 when the PDU is empty or longer
 * than OMNIMODBUS_PDU_MAX, or the frame does not fit into size.
 *
 * A client takes a new transaction identifier for each request on a connection, also when it
 * repeats one, for example from a counter (MTG 4.4.1.2). Otherwise the late reply to an earlier
 * request passes for the reply to this one. */
size_t omnimodbus_tcp_frame_finish(uint8_t *frame, size_t size, uint16_t transaction, uint8_t unit,
				   size_t pdu_length);

struct omnimodbus_tcp_frame {
	uint16_t transaction;
	uint8_t unit;
	const uint8_t *pdu;
	size_t pdu_length;
};

/* Collects the bytes of one connection. Zero-initialise it for each new connection; the members are
 * private. */
struct omnimodbus_tcp_decoder {
	uint8_t buffer[OMNIMODBUS_TCP_FRAME_MAX];
	size_t length;
	bool returned; /* The buffer holds the frame of the last call, not the start of the next. */
};

/* Takes received bytes up to the end of the next frame, and moves *data and *length past them. A
 * complete frame has a PDU of at least one byte; frame->pdu is NULL when all bytes are taken and
 * the frame needs more. Call it again until *length is 0 or the result is not OMNIMODBUS_OK. The
 * PDU stays valid until the next call.
 *
 * The decoder does not know the time. The caller limits the time from the first byte of a frame to
 * its last and then closes the connection, because a peer that stops inside a frame would hold it
 * for ever.
 *
 * OMNIMODBUS_ERROR_PROTOCOL_ID or OMNIMODBUS_ERROR_LENGTH_FIELD means that the start of the next
 * frame is unknown. The caller closes the connection: every later call returns the same result and
 * takes nothing. */
enum omnimodbus_result omnimodbus_tcp_decode(struct omnimodbus_tcp_decoder *decoder,
					     const uint8_t **data, size_t *length,
					     struct omnimodbus_tcp_frame *frame);

/* How many bytes the decoder still needs, at least 1, before the next step: first the bytes up to
 * the length field, then the rest of the frame. A caller that receives at most this many bytes and
 * gives them all to omnimodbus_tcp_decode() never takes a byte of the next frame, so it needs no
 * buffer of its own for what follows. After omnimodbus_tcp_decode() returned a frame, the number is
 * that of the next one. Returns 0 only after a broken header, which no more bytes can repair. */
size_t omnimodbus_tcp_decoder_missing(const struct omnimodbus_tcp_decoder *decoder);

/* Whether a reply belongs to the request with this transaction identifier. If not, discard it and
 * go on waiting (MTG 4.4.1.3): it may be the late reply to an earlier request, and the connection
 * is still good. A frame without a PDU is not complete and belongs to no request.
 *
 * The unit is not checked: the connection identifies a directly connected device, whose unit has no
 * meaning (MTG 4.4.1.3), and the transaction already ties the reply of a gateway to its request.
 * A client of a gateway may compare reply->unit too: there it names the device that replied. */
bool omnimodbus_tcp_reply_matches(const struct omnimodbus_tcp_frame *reply, uint16_t transaction);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_TCP_FRAME_H_ */
