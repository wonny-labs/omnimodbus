# omnimodbus

omnimodbus is a C library for Modbus, for developers of a Modbus client, server or serial master. This page says what the library does and how to build, use and test it.

The library turns bytes into Modbus requests and replies, and back. It opens no socket and no serial port, has no thread, allocates no memory and never waits: your code does all of that. It needs only a C99 compiler and `memcpy()`, `memcmp()` and `memset()`, and it also works as a Zephyr module.

| Header | Contents |
|---|---|
| [`pdu.h`](include/omnimodbus/pdu.h) | The protocol data unit (PDU), the part of a message that is the same on TCP and on a serial line: build a request, check a reply, answer a request |
| [`tcp_frame.h`](include/omnimodbus/tcp_frame.h) | Frames on TCP: write the header, and collect the frames from the received bytes of one connection |
| [`rtu_frame.h`](include/omnimodbus/rtu_frame.h) | Frames on a serial line in RTU (remote terminal unit) mode, for the master: add the unit and the checksum, and check a received frame |

The headers hold the full contract of each function. ASCII mode and a server on a serial line are not supported.

## Function codes

| Codes | Client: request and reply check | Server |
|---|---|---|
| 1, 2, 3, 4 (read), 5, 6 (write one), 15, 16 (write several) | yes | yes |
| 17 (report server ID), 22 (mask write register), 23 (read and write registers) | no | yes |
| Any other | no | answered with exception 1 |

## Add it to a build

**CMake, without Zephyr.** Add the folder and link the target:

```cmake
add_subdirectory(omnimodbus)
target_link_libraries(my_program PRIVATE omnimodbus::omnimodbus)
```

**Zephyr.** Add the folder as a module, in the west manifest or with `-DZEPHYR_EXTRA_MODULES=<absolute path>`, and set `CONFIG_OMNIMODBUS=y`. The library does not use Zephyr's own Modbus stack (`CONFIG_MODBUS`); the two have different names, so that one image can hold both.

## TCP client

Build the PDU behind the space for the header, then finish the frame in place:

```c
#include <omnimodbus/tcp_frame.h>

/* Returns the number of bytes to send. */
size_t make_request(uint8_t frame[OMB_TCP_FRAME_MAX], uint16_t transaction, size_t *pdu_length)
{
	*pdu_length = omb_request_read(&frame[OMB_TCP_HEADER_LENGTH], OMB_PDU_MAX,
				       OMB_READ_HOLDING_REGISTERS, 100, 2);

	return omb_tcp_frame_finish(frame, OMB_TCP_FRAME_MAX, transaction, 1, *pdu_length);
}
```

Give the received bytes to the decoder. Use one decoder for each connection, set to zero when the connection opens:

```c
/* Returns true when the reply to this request has arrived; *result then says what it was. */
bool take_bytes(struct omb_tcp_decoder *decoder, const uint8_t *data, size_t length,
		const uint8_t *request, size_t request_length, uint16_t transaction,
		uint16_t registers[2], enum omb_result *result)
{
	while (length > 0) {
		struct omb_tcp_frame reply;
		const uint8_t *values;

		*result = omb_tcp_decode(decoder, &data, &length, &reply);
		if (*result != OMB_OK) {
			return true; /* Close the connection. */
		}
		if (reply.pdu == NULL || !omb_tcp_reply_matches(&reply, transaction)) {
			continue; /* Not complete yet, or the late reply to an earlier request. */
		}
		*result = omb_reply_check(request, request_length, reply.pdu, reply.pdu_length,
					  &values);
		if (*result == OMB_OK) {
			omb_get_registers(registers, values, 2);
		}
		return true;
	}
	return false;
}
```

Take a new transaction identifier for each request on a connection, also when you repeat one. This example has one open request at a time. With more open requests, keep the bytes that are left after a reply and decode them too.

`request` is the request PDU, so `&frame[OMB_TCP_HEADER_LENGTH]` from above.

A result from 1 to 0x0B is the exception code that the server sent. The errors that the library itself finds start at 0x100.

## Server

`omb_server_reply()` checks a request PDU, calls your callbacks for the data and writes the reply PDU:

```c
#include <omnimodbus/tcp_frame.h>

extern const struct omb_server_callbacks callbacks;

/* Answers one received frame. Returns the number of bytes to send, or 0 for no reply. */
size_t answer(const struct omb_tcp_frame *request, void *context,
	      uint8_t frame[OMB_TCP_FRAME_MAX])
{
	size_t length = omb_server_reply(&callbacks, context, request->pdu, request->pdu_length,
					 &frame[OMB_TCP_HEADER_LENGTH], OMB_PDU_MAX);

	return omb_tcp_frame_finish(frame, OMB_TCP_FRAME_MAX, request->transaction,
				    request->unit, length);
}
```

- A function code whose callback is `NULL` is answered with exception 1. Codes 22 and 23 need both `read_registers` and `write_registers`. A server that sets a callback but does not offer all of its codes checks the function code before the call.
- A callback gets only a valid quantity and an address range inside 0 to 65535. It refuses the addresses that its own tables do not have.
- One request is one call for the whole block, also when it writes 123 registers. Codes 22 and 23 are the exception: code 22 makes a read and a write call, and code 23 a read, a write and a second read call.
- **A write callback that refuses must not have stored any part of the write**, because the client reads an exception as "nothing changed". The first read of code 23 only shows that the read is allowed, before anything is written. If the second one is refused all the same, the write stays.
- Limit the time from the first byte of a TCP frame to its last, and then close the connection. The decoder does not know the time, so a client that stops inside a frame would hold its connection for ever. A client needs the same limit for replies.

## Serial master

Build the PDU at offset `OMB_RTU_HEADER_LENGTH` and call `omb_rtu_frame_finish()`, which adds the unit and the checksum. Your code finds the end of the reply by the silence on the line. Then call `omb_rtu_reply_check()`, and give the PDU that it returns to `omb_reply_check()`.

- Discard received bytes before you send, and any echo of your own bytes.
- After `OMB_ERROR_UNIT_MISMATCH`, go on waiting until your timeout ends.
- After `OMB_ERROR_FRAME_TOO_LONG`, `OMB_ERROR_MALFORMED` or `OMB_ERROR_CHECKSUM` from `omb_rtu_reply_check()`, and after `OMB_ERROR_FUNCTION_MISMATCH` or `OMB_ERROR_MALFORMED` from `omb_reply_check()`, send nothing until your timeout ends. The reply may still come, and it would pass for the reply to a new request.
- Do not wait for a reply to a broadcast (unit 0).

## Threads

The library has no global or static variables that change. You can use any number of clients, servers and connections at the same time, in any threads, without a lock, as long as each call has its own buffers and decoder.

The library takes no lock, so your code protects what threads share:

- **A decoder or buffer** used by several threads needs a lock.
- **The data behind the callbacks** needs a lock when anything else uses it. Hold it during the whole `omb_server_reply()` call, not in each callback, because codes 22 and 23 read and write in several callbacks. The call never waits, unless your callbacks do.

## Tests

The tests run on the host and need only CMake 3.20 or later and GCC or Clang:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

To find memory errors and undefined behaviour, build them with sanitizers. If AddressSanitizer does not work on your host, use `undefined` alone:

```sh
cmake -S . -B build-sanitizers -DOMNIMODBUS_SANITIZERS=address,undefined
cmake --build build-sanitizers
ctest --test-dir build-sanitizers --output-on-failure
```

`tests/zephyr` only builds the library with Zephyr, alone and together with Zephyr's own Modbus stack. Run it with twister, Zephyr's test runner.

## Licence

Apache-2.0, see [LICENSE](LICENSE).
