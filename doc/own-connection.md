# Use your own connection

For a developer who wants Modbus on a medium or system that the library does not have.

A *PDU* (protocol data unit) is the part of a message that is the same on TCP and on a serial line: the function code and its data. A *unit* is the address of a device, also called slave ID.

There are two ways:

- **Keep `client.h` and `server.h`** and write a `struct omnimodbus_transport` for your medium. All their calls then work on it. [`transport.h`](../include/omnimodbus/transport.h) says what each function must do.
- **Use only the messages and frames.** Your code does the input, the output and the time limits. This part needs only a C99 compiler and `memcpy()`, `memcmp()` and `memset()`. The rest of this page is about this way.

## TCP client with your own connection

Build the PDU behind the space for the header, then finish the frame in place:

```c
#include <omnimodbus/tcp_frame.h>

/* Returns the number of bytes to send. */
size_t make_request(uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX], uint16_t transaction, size_t *pdu_length)
{
	*pdu_length = omnimodbus_request_read(&frame[OMNIMODBUS_TCP_HEADER_LENGTH], OMNIMODBUS_PDU_MAX,
				       OMNIMODBUS_READ_HOLDING_REGISTERS, 100, 2);

	return omnimodbus_tcp_frame_finish(frame, OMNIMODBUS_TCP_FRAME_MAX, transaction, 1, *pdu_length);
}
```

Give the received bytes to the decoder. Use one decoder for each connection, set to zero when the connection opens:

```c
/* Returns true when the reply to this request has arrived; *result then says what it was. */
bool take_bytes(struct omnimodbus_tcp_decoder *decoder, const uint8_t *data, size_t length,
		const uint8_t *request, size_t request_length, uint16_t transaction,
		uint16_t registers[2], enum omnimodbus_result *result)
{
	while (length > 0) {
		struct omnimodbus_tcp_frame reply;
		const uint8_t *values;

		*result = omnimodbus_tcp_decode(decoder, &data, &length, &reply);
		if (*result != OMNIMODBUS_OK) {
			return true; /* Close the connection. */
		}
		if (reply.pdu == NULL || !omnimodbus_tcp_reply_matches(&reply, transaction)) {
			continue; /* Not complete yet, or the late reply to an earlier request. */
		}
		*result = omnimodbus_reply_check(request, request_length, reply.pdu, reply.pdu_length,
					  &values);
		if (*result == OMNIMODBUS_OK) {
			omnimodbus_get_registers(registers, values, 2);
		}
		return true;
	}
	return false;
}
```

Take a new transaction identifier for each request on a connection, also when you repeat one. This example has one open request at a time. With more open requests, keep the bytes that are left after a reply and decode them too.

`request` is the request PDU, so `&frame[OMNIMODBUS_TCP_HEADER_LENGTH]` from above.

A result from 1 to 0x0B is the exception code that the server sent. The errors that the library itself finds start at 0x100.

## TCP server with your own connection

`omnimodbus_server_reply()` checks a request PDU, calls [your callbacks](server.md#your-own-data-functions) for the data and writes the reply PDU:

```c
#include <omnimodbus/tcp_frame.h>

extern const struct omnimodbus_server_callbacks callbacks;

/* Answers one received frame. Returns the number of bytes to send, or 0 for no reply. */
size_t answer(const struct omnimodbus_tcp_frame *request, void *context,
	      const struct omnimodbus_address *peer, uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX])
{
	const struct omnimodbus_access access = {
		.context = context, .unit = request->unit, .peer = peer};
	size_t length = omnimodbus_server_reply(&callbacks, &access, request->pdu, request->pdu_length,
					 &frame[OMNIMODBUS_TCP_HEADER_LENGTH], OMNIMODBUS_PDU_MAX);

	return omnimodbus_tcp_frame_finish(frame, OMNIMODBUS_TCP_FRAME_MAX, request->transaction,
				    request->unit, length);
}
```

- `omnimodbus_tcp_decoder_missing()` says how many bytes the decoder still needs. If you never ask the socket for more, the next request waits in the system and you need no buffer for it.
- Limit the time from the first byte of a TCP frame to its last, and then close the connection. The decoder does not know the time, so a client that stops inside a frame would hold its connection for ever. A client needs the same limit for replies.

## Serial master with your own port

Build the PDU at offset `OMNIMODBUS_RTU_HEADER_LENGTH` and call `omnimodbus_rtu_frame_finish()`, which adds the unit and the checksum. Its argument `unit_max` is the highest unit that you allow: `OMNIMODBUS_RTU_UNIT_MAX`, unless a device uses the reserved units 248 to 255. While you receive, `omnimodbus_rtu_reply_missing()` says how many bytes the reply still needs. Receive no more than that. When it returns 0, the reply has ended; if the line pauses earlier, the reply is damaged. For `OMNIMODBUS_RTU_LENGTH_UNKNOWN`, only a pause ends the reply. Then call `omnimodbus_rtu_reply_check()`, and give the PDU that it returns to `omnimodbus_reply_check()`.

- Discard received bytes before you send, and any echo of your own bytes.
- After `OMNIMODBUS_ERROR_UNIT_MISMATCH`, go on waiting until your timeout ends.
- After `OMNIMODBUS_ERROR_FRAME_TOO_LONG`, `OMNIMODBUS_ERROR_MALFORMED` or `OMNIMODBUS_ERROR_CHECKSUM` from `omnimodbus_rtu_reply_check()`, and after `OMNIMODBUS_ERROR_FUNCTION_MISMATCH` or `OMNIMODBUS_ERROR_MALFORMED` from `omnimodbus_reply_check()`, send nothing until your timeout ends. The reply may still come, and it would pass for the reply to a new request.
- Do not wait for a reply to a broadcast (unit 0).

## Serial slave with your own port

Collect the received bytes in a buffer of at least 264 bytes: the longest frame, 256, and a short request behind it. `omnimodbus_rtu_next_request()` finds the request for your unit in them:

```c
#include <omnimodbus/rtu_frame.h>

/* Looks for a request in the buffer and answers it. Returns the number of bytes to remove from the
 * front. *reply_length is the number of bytes to send; 0 for no reply. */
size_t take_request(const struct omnimodbus_server_callbacks *callbacks, void *context, uint8_t unit,
		    const uint8_t *data, size_t length, enum omnimodbus_rtu_line line,
		    uint8_t reply[OMNIMODBUS_RTU_FRAME_MAX], size_t *reply_length,
		    enum omnimodbus_result *result)
{
	struct omnimodbus_access access = {.context = context};
	struct omnimodbus_rtu_request request;
	size_t used;

	*reply_length = 0;
	*result = omnimodbus_rtu_next_request(data, length, line, unit, &used, &request);
	if (*result != OMNIMODBUS_OK) {
		return used;
	}
	access.unit = request.unit;
	*reply_length = omnimodbus_server_reply(callbacks, &access, request.pdu, request.pdu_length,
					 &reply[OMNIMODBUS_RTU_HEADER_LENGTH], OMNIMODBUS_PDU_MAX);
	if (request.unit == OMNIMODBUS_RTU_BROADCAST) {
		*reply_length = 0; /* Every slave carries it out, and nobody replies. */
	} else {
		*reply_length = omnimodbus_rtu_frame_finish(reply, OMNIMODBUS_RTU_FRAME_MAX, unit,
						     OMNIMODBUS_RTU_UNIT_MAX, *reply_length);
	}
	return used;
}
```

- Call it after each read with `OMNIMODBUS_RTU_ACTIVE`, and again when the line has been silent: with `OMNIMODBUS_RTU_SILENT` after 3.5 characters, and with `OMNIMODBUS_RTU_PAUSED` after a time that is also longer than your system can delay a part of a frame, about 20 ms for a USB adapter. A request is carried out only when the line is silent behind it.
- **Never pass `OMNIMODBUS_RTU_PAUSED` too early.** Data inside a frame can look like a write, and this time keeps the slave from carrying it out. If your system adds no delay, both times are the same: pass only `OMNIMODBUS_RTU_PAUSED`.
- **After a result other than `OMNIMODBUS_OK` and `OMNIMODBUS_PENDING`, drop everything that arrives before the next pause**, because nobody knows where the next frame starts. If the line was already `OMNIMODBUS_RTU_PAUSED`, drop nothing: the next byte starts a new frame.
- Call it within the time that the master waits after a broadcast, usually 100 ms. A broadcast with other bytes behind it is dropped, and the master does not notice.
- Discard the echo of your own bytes. The reply to code 6 equals its request, so a slave that reads its echo writes again.
- A function code that is not public has no known length. Its frame ends only at a pause, and a request right behind it is lost. This also holds for 43/13 and for code 8 with sub-function 0.
