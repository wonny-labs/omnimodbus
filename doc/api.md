# API reference of OmniModbus

For a developer who looks for a call, a setting or a result. This page lists what each header has. **The header holds the full contract** of each call: its arguments, limits and results. The [guides](README.md#guides) show how to use the calls.

`#include <omnimodbus.h>` brings in every header that your system has. All names start with `omb_` or `OMB_`.

| Header | Contents | Linux | Zephyr |
|---|---|---|---|
| [`client.h`](#clienth) | TCP client and serial master | yes | yes |
| [`server.h`](#serverh) | TCP server and serial slave, with ready-made tables | yes | yes |
| [`tcp.h`](#tcph) | TCP connections | yes | yes, 4.4 or later |
| [`serial_linux.h`](#serial_linuxh) | Serial port, with RS-485 | yes | no |
| [`serial_zephyr.h`](#serial_zephyrh) | The same for a UART of Zephyr | no | yes, 4.5 |
| [`convert.h`](#converth) | Numbers of 32 and 64 bits, `float`, and single bits | yes | yes |
| [`pdu.h`](#pduh) | Results; requests and replies without a connection | yes | yes |
| [`tcp_frame.h`](#tcp_frameh) | Frames on TCP | yes | yes |
| [`rtu_frame.h`](#rtu_frameh) | Frames on a serial line (RTU) | yes | yes |
| [`transport.h`](#transporth) | The interface to a connection or line | yes | yes |
| [`version.h`](#versionh) | The version | yes | yes |

**Stability:** until 1.0, every header may change with a new version, also `pdu.h`, `tcp_frame.h` and `rtu_frame.h`. The numbers of the results stay.

## Results

Most calls that can fail return `enum omb_result`. **The calls that build a message return its length instead, and 0 when they fail:** `omb_pdu_build_*()`, `omb_tcp_frame_finish()`, `omb_rtu_frame_finish()` and `omb_pdu_answer()`. `omb_result_text()` gives a short English text for a result. Do not store a result in 8 bits.

| Value | Name | Meaning |
|---|---|---|
| 0 | `OMB_OK` | Success |
| 1 | `OMB_ILLEGAL_FUNCTION` | Exception: the server does not offer this function code |
| 2 | `OMB_ILLEGAL_DATA_ADDRESS` | Exception: the server does not have this address |
| 3 | `OMB_ILLEGAL_DATA_VALUE` | Exception: a value in the request is not allowed |
| 4 | `OMB_SERVER_DEVICE_FAILURE` | Exception: the server failed |
| 5 | `OMB_ACKNOWLEDGE` | Exception: the server is still working on the request |
| 6 | `OMB_SERVER_DEVICE_BUSY` | Exception: the server is busy |
| 8 | `OMB_MEMORY_PARITY_ERROR` | Exception: the memory of the server is damaged |
| 0x0A | `OMB_GATEWAY_PATH_UNAVAILABLE` | Exception: the gateway cannot forward the request |
| 0x0B | `OMB_GATEWAY_TARGET_FAILED` | Exception: the device behind the gateway did not answer |
| 0x100 | `OMB_ERROR_MALFORMED` | The message has a wrong length or contents |
| 0x101 | `OMB_ERROR_FUNCTION_MISMATCH` | The reply has the function code of another request |
| 0x102 | `OMB_ERROR_PROTOCOL_ID` | TCP: the protocol identifier is not 0 |
| 0x103 | `OMB_ERROR_LENGTH_FIELD` | TCP: the length field is not 2 to 254 |
| 0x104 | `OMB_ERROR_FRAME_TOO_LONG` | Serial line: longer than a frame can be |
| 0x105 | `OMB_ERROR_CHECKSUM` | Serial line: the checksum does not match |
| 0x106 | `OMB_ERROR_UNIT_MISMATCH` | Serial line: the frame is from or for another unit |
| 0x107 | `OMB_ERROR_TIMEOUT` | A time limit has passed |
| 0x108 | `OMB_ERROR_CLOSED` | The peer closed the connection, or there is none any more |
| 0x109 | `OMB_ERROR_SYSTEM` | A system call failed; `system_error` in the transport has the `errno` value |
| 0x10A | `OMB_ERROR_ARGUMENT` | The call itself is wrong, and nothing was sent |
| 0x10B | `OMB_ERROR_BUSY` | A request is still open |
| 0x10C | `OMB_ERROR_NOT_SUPPORTED` | The driver cannot do this |
| 0x10D | `OMB_ERROR_HOST` | The host name was not found |
| 0x10E | `OMB_ERROR_LINE` | Serial line: parity, framing, overrun or a wrong echo |
| 0x10F | `OMB_ERROR_NOT_OPEN` | The client or server is not open; nothing was sent. A lost connection is `OMB_ERROR_CLOSED` |
| 0x110 | `OMB_ERROR_ALREADY_OPEN` | The client, server or transport is open already, or a client or server was not initialised with zeros |
| 0x200 | `OMB_PENDING` | Not finished yet, and not an error |

Any other value from 1 to 0xFF is an exception code that the specification does not define. Some devices send such codes; look in the manual of the device.

## Function codes

| Code | Client call | Server: callback that it needs |
|---|---|---|
| 1 | `omb_read_coils()` | `read_bits` |
| 2 | `omb_read_discrete_inputs()` | `read_bits` |
| 3 | `omb_read_holding_registers()` | `read_registers` |
| 4 | `omb_read_input_registers()` | `read_registers` |
| 5 | `omb_write_coil()` | `write_coils` |
| 6 | `omb_write_register()` | `write_registers` |
| 15 | `omb_write_coils()` | `write_coils` |
| 16 | `omb_write_registers()` | `write_registers` |
| 17 | `omb_report_server_id()` | `report_server_id` |
| 22 | `omb_mask_write_register()` | `read_registers` and `write_registers` |
| 23 | `omb_write_read_registers()` | `read_registers` and `write_registers` |
| Any other from 1 to 127 | `omb_raw_request()` | `other_function` |

The ready-made tables serve all codes with a name in this table, except 17. Without its callback, a code gets exception 1.

## `client.h`

[Header](../include/omnimodbus/client.h)

| Name | Purpose |
|---|---|
| The calls of [Function codes](#function-codes) | Send one request and wait for the reply |
| `omb_client_open()` | Starts to connect, or opens the port, and reports what fails at once |
| `omb_client_close()` | Closes the connection and drops an open request |
| `omb_client_start()` | Accepts a request for the step form |
| `omb_client_step()` | Goes on with the open request, without waiting |
| `omb_client_deadline()` | When to step at the latest |
| `omb_client_is_connected()` | Whether the client has a connection, as far as it knows |
| `struct omb_client` | One client; set it to zero before the first open |
| `struct omb_client_settings` | Settings, see below |
| `struct omb_request` | A request for `omb_client_start()` |

The signatures of the request calls, as the header has them:

```c
enum omb_result omb_read_coils(struct omb_client *client, uint8_t unit,
			       uint16_t address, uint16_t quantity, uint8_t *bits);

enum omb_result omb_read_discrete_inputs(struct omb_client *client,
					 uint8_t unit, uint16_t address,
					 uint16_t quantity, uint8_t *bits);

enum omb_result omb_read_holding_registers(struct omb_client *client,
					   uint8_t unit, uint16_t address,
					   uint16_t quantity, uint16_t *registers);

enum omb_result omb_read_input_registers(struct omb_client *client,
					 uint8_t unit, uint16_t address,
					 uint16_t quantity, uint16_t *registers);

enum omb_result omb_write_coil(struct omb_client *client, uint8_t unit,
			       uint16_t address, bool on);

enum omb_result omb_write_register(struct omb_client *client, uint8_t unit,
				   uint16_t address, uint16_t value);

enum omb_result omb_write_coils(struct omb_client *client, uint8_t unit,
				uint16_t address, uint16_t quantity,
				const uint8_t *bits);

enum omb_result omb_write_registers(struct omb_client *client, uint8_t unit,
				    uint16_t address, uint16_t quantity,
				    const uint16_t *registers);

enum omb_result omb_report_server_id(struct omb_client *client, uint8_t unit,
				     uint8_t *data, size_t size, size_t *length);

enum omb_result omb_mask_write_register(struct omb_client *client,
					uint8_t unit, uint16_t address,
					uint16_t and_mask, uint16_t or_mask);

enum omb_result omb_write_read_registers(struct omb_client *client,
					 uint8_t unit, uint16_t write_address,
					 uint16_t write_quantity,
					 const uint16_t *write_registers,
					 uint16_t read_address,
					 uint16_t read_quantity, uint16_t *registers);

enum omb_result omb_raw_request(struct omb_client *client, uint8_t unit,
				const uint8_t *request, size_t request_length,
				uint8_t *reply, size_t reply_size,
				size_t *reply_length);
```

In the settings, 0 means the default. Pass `NULL` for all defaults.

| Setting | Default | Meaning |
|---|---|---|
| `connect_ms` | 5000 | TCP: time for one attempt to connect |
| `reply_ms` | 1000 | From the end of the request to the first byte of the reply |
| `byte_gap_ms` | no limit | TCP: from one byte of a reply to the next |
| `whole_reply_ms` | 5000 | TCP: from the first to the last byte of a reply |
| `broadcast_ms` | 100 | Serial line: wait after a broadcast |
| `retries` | 0 | How often to repeat a request without a valid reply. A repeated write can be carried out twice |
| `reconnect` | off | Connect again when a request finds the connection closed |
| `unit_max` | 247 | Serial line: the highest unit of a request. Up to 255 for devices that use the reserved units |
| `trace`, `trace_context` | none | A function that gets each frame |

## `server.h`

[Header](../include/omnimodbus/server.h)

| Name | Purpose |
|---|---|
| `omb_server_open()` | Starts to listen, or opens the port |
| `omb_server_close()` | Closes all connections and stops listening |
| `omb_server_run()` | Waits until there is something to do, then does one step |
| `omb_server_step()` | Serves what has arrived, without waiting |
| `omb_server_deadline()` | When to step at the latest |
| `omb_server_peer()` | TCP: the address of the client on a connection, or `NULL` |
| `omb_table_callbacks` | Ready-made callbacks for data in arrays |
| `struct omb_tables` | The four arrays, each with its start address and length: `struct omb_bit_table`, `struct omb_register_table` |
| `struct omb_server` | One server; set it to zero before the first open |
| `struct omb_server_connection` | Memory for one client, or for the serial line |
| `struct omb_server_settings` | Settings, see below |

In the settings, 0 means the default. `callbacks`, `connections` and `connection_count` are always needed, and `unit` on a serial line.

| Setting | Default | Meaning |
|---|---|---|
| `callbacks`, `context` | – | The data, and a pointer for the callbacks and for `accept`, `closed`, `begin` and `end` |
| `connections`, `connection_count` | – | Memory for the clients, and how many can be connected at the same time |
| `unit` | – | Serial line: the unit of this slave, 1 to `unit_max` |
| `unit_max` | 247 | Serial line: the highest unit that this slave may have, up to 255 |
| `request_age_ms` | 500 | Serial line: how old a request may be when its reply begins |
| `accept` | every client | TCP: whether a new client may connect |
| `closed` | none | TCP: a client has lost its connection, and why |
| `begin`, `end` | none | Called around each request, for a lock |
| `byte_gap_ms` | no limit | TCP: from one byte of a request to the next |
| `whole_message_ms` | 5000 | TCP: from the first to the last byte of a request |
| `send_ms` | 5000 | Time to send a reply: for a TCP client to take it, or for the serial driver to send it |
| `idle_ms` | never | TCP: closes a connection without a request for this time |
| `replace_idle_ms` | 60000 | TCP: how long a connection must be idle before a new client can take its place |
| `trace`, `trace_context` | none | A function that gets each frame |

## `tcp.h`

[Header](../include/omnimodbus/tcp.h). On Zephyr, a call can [wait for a short time](event-loop.md#exception-2-tcp-on-zephyr-without-a-free-network-buffer).

| Name | Purpose |
|---|---|
| `omb_tcp_client_init()` | Stores the address of a server. It [waits](event-loop.md#exception-1-the-lookup-of-a-host-name) if it must look up a name |
| `omb_tcp_server_init()` | Stores the address on which a server listens |
| `omb_tcp_port()` | The port on which a server listens now |
| `omb_tcp_poll_entries()` | What to wait for, for your own `poll()` |
| `struct omb_tcp` | The connection; give its member `transport` to the open call |
| `omb_pollfd` | An entry of `poll()`, or of `zsock_poll()` on Zephyr. A server needs memory for one for each client, and one more |
| `OMB_TCP_PORT` | 502 |
| `OMB_UNIT_TCP` | 255, the unit of a device that is connected directly by TCP |
| `OMB_TCP_ADDRESSES` | How many addresses of a host name are kept: 4 |

## `serial_linux.h`

[Header](../include/omnimodbus/serial_linux.h)

| Name | Purpose |
|---|---|
| `omb_serial_linux_init()` | Copies the name of the port and its settings |
| `omb_serial_poll_entries()` | What to wait for, for your own `poll()` |
| `struct omb_serial` | The port; give its member `transport` to the open call |
| `struct omb_serial_settings` | Settings, see below |
| `OMB_SERIAL_DEVICE_SIZE` | 256: the longest name of a device, with the zero at its end |

In the settings, 0 means the default. Pass `NULL` for all defaults. There are always 8 data bits.

| Setting | Default | Meaning |
|---|---|---|
| `baud` | 19200 | Any rate that the driver accepts |
| `parity` | `OMB_PARITY_EVEN` | Also `OMB_PARITY_ODD`, `OMB_PARITY_NONE` |
| `stop_bits` | 1 | 1 or 2 |
| `mode` | `OMB_SERIAL_NORMAL` | The [mode in which the UART is used](serial-line.md#the-serial-mode): the ordinary UART mode, for RS-232 or an adapter that switches by itself. `OMB_SERIAL_RS485`: the RS-485 mode of the driver, with RTS. `OMB_SERIAL_RTS`: the library toggles RTS |
| `rts_on_send` | `OMB_RTS_UNCHANGED` | The level of RTS while the port sends: `OMB_RTS_HIGH`, `OMB_RTS_LOW` |
| `rts_before_ms`, `rts_after_ms` | as the driver has them, or 0 | Delays around the sent bytes |
| `set_direction`, `direction_context` | none | Only for `OMB_SERIAL_RTS`: your function that switches in place of RTS |
| `silence_us` | 3.5 characters, or 1750 above 19200 baud | The silence that ends a frame |
| `piece_gap_ms` | 20 | The longest delay that the adapter or driver adds inside a frame |
| `local_echo` | off | The line returns the sent bytes |
| `ignores_baud` | off | The line is faster than the baud rate, as with simulators, `socat` and devices with a USB port of their own; only with `OMB_SERIAL_NORMAL` |

## `serial_zephyr.h`

[Header](../include/omnimodbus/serial_zephyr.h). It needs `CONFIG_OMNIMODBUS_SERIAL`, which is on when `CONFIG_UART_INTERRUPT_DRIVEN` is. With a few UART drivers, the step that sends can [wait](event-loop.md#exception-3-a-serial-line-on-zephyr-with-a-pl011-or-ambiq-uart).

| Name | Purpose |
|---|---|
| `omb_serial_zephyr_init()` | Stores the UART and its settings |
| `omb_serial_poll_entries()` | What to wait for, for your own `zsock_poll()`; only with `CONFIG_OMNIMODBUS_SERIAL_POLL` |
| `struct omb_serial` | The port; give its member `transport` to the open call |
| `struct omb_serial_settings` | Settings, see below |

The settings `baud`, `parity`, `stop_bits`, `silence_us` and `local_echo` are those of [`serial_linux.h`](#serial_linuxh). These differ:

| Setting | Default | Meaning |
|---|---|---|
| `mode` | `OMB_SERIAL_NORMAL` | The ordinary UART mode. The library does not touch the direction, except that it drives the two pins below if you name them. `OMB_SERIAL_RS485`: the RS-485 mode of the UART driver |
| `driver_enable`, `receiver_enable` | no pin | RS-485: the pins with which the library switches the transceiver |
| `piece_gap_ms` | 0 | The longest delay that the UART adds inside a frame |

## `convert.h`

[Header](../include/omnimodbus/convert.h). The order is `OMB_ORDER_ABCD`, `OMB_ORDER_BADC`, `OMB_ORDER_CDAB` or `OMB_ORDER_DCBA`.

| Name | Purpose |
|---|---|
| `omb_get_uint32()`, `omb_set_uint32()` | A number of 32 bits in two registers |
| `omb_get_uint64()`, `omb_set_uint64()` | A number of 64 bits in four registers |
| `omb_get_float()`, `omb_set_float()` | A `float` in two registers |
| `omb_get_bit()`, `omb_set_bit()` | One bit of an array of coils or discrete inputs |

## `pdu.h`

[Header](../include/omnimodbus/pdu.h). Nothing here waits or uses a connection.

| Name | Purpose |
|---|---|
| `omb_result_text()` | A text for a result |
| `omb_pdu_build_read()` | Builds a request with code 1 to 4 |
| `omb_pdu_build_write_coils()` | The same for codes 5 and 15 |
| `omb_pdu_build_write_registers()` | The same for codes 6 and 16 |
| `omb_pdu_build_report_server_id()` | The same for code 17 |
| `omb_pdu_build_mask_write_register()` | The same for code 22 |
| `omb_pdu_build_write_read_registers()` | The same for code 23 |
| `omb_pdu_reply_check()` | Checks a reply against its request and finds the data in it |
| `omb_copy_bits()`, `omb_get_registers()` | Copy the data of a reply |
| `omb_pdu_answer()` | Answers a request with your callbacks |
| `struct omb_server_callbacks` | The data functions of a server |
| `struct omb_access` | What each callback gets: context, unit and address of the client |
| `struct omb_peer_address` | The address of a TCP client |
| `enum omb_function`, `enum omb_table` | Names for function codes and for the four tables |

| Limit of one request | Value |
|---|---|
| `OMB_READ_BITS_MAX` | 2000 |
| `OMB_WRITE_BITS_MAX` | 1968 |
| `OMB_READ_REGISTERS_MAX` | 125 |
| `OMB_WRITE_REGISTERS_MAX` | 123 |
| `OMB_WRITE_READ_REGISTERS_WRITE_MAX` (registers that code 23 writes) | 121 |
| `OMB_PDU_MAX` | 253 bytes |

`OMB_BITS_TO_BYTES()` gives the size of an array for a number of bits. `OMB_EXCEPTION_FLAG` marks the function code of an exception reply.

## `tcp_frame.h`

[Header](../include/omnimodbus/tcp_frame.h). Nothing here waits or uses a socket.

| Name | Purpose |
|---|---|
| `omb_tcp_frame_finish()` | Writes the header in front of a PDU |
| `omb_tcp_decode()` | Collects frames from received bytes |
| `omb_tcp_decoder_missing()` | How many bytes the current step still needs |
| `omb_tcp_reply_matches()` | Whether a reply belongs to a request |
| `struct omb_tcp_decoder`, `struct omb_tcp_frame` | The decoder of one connection, and a frame |
| `OMB_TCP_HEADER_LENGTH`, `OMB_TCP_FRAME_MAX` | 7 and 260 bytes |

## `rtu_frame.h`

[Header](../include/omnimodbus/rtu_frame.h). Nothing here waits or uses a serial port.

| Name | Purpose |
|---|---|
| `omb_rtu_frame_finish()` | Adds the unit and the checksum to a PDU |
| `omb_rtu_reply_check()` | Master: checks a received frame |
| `omb_rtu_reply_missing()` | Master: how many bytes the reply still needs, or `OMB_RTU_LENGTH_UNKNOWN` |
| `omb_rtu_next_request()` | Slave: finds the request for its unit in the received bytes |
| `struct omb_rtu_request` | A request that was found |
| `enum omb_rtu_line` | How long the line has been silent: `OMB_RTU_ACTIVE`, `OMB_RTU_SILENT`, `OMB_RTU_PAUSED` |
| `OMB_RTU_BROADCAST`, `OMB_RTU_UNIT_MAX` | Units 0 and 247 |
| `OMB_RTU_HEADER_LENGTH`, `OMB_RTU_CRC_LENGTH`, `OMB_RTU_FRAME_MAX` | 1, 2 and 256 bytes |

## `transport.h`

[Header](../include/omnimodbus/transport.h). You need this header only for a trace, for your own event loop, or to write a transport.

| Name | Purpose |
|---|---|
| `omb_poll_timeout()` | The time until a deadline, as the time-out of your own `poll()` |
| `struct omb_transport` | A connection or line. `system_error` has the `errno` value behind the last `OMB_ERROR_SYSTEM`; `step_us` says when the transport itself needs a step |
| `struct omb_transport_ops` | The functions of a transport |
| `struct omb_received` | What a transport received |
| `struct omb_trace_event` | One frame, for the function `trace` in the settings |
| `enum omb_framing` | `OMB_FRAMING_TCP` or `OMB_FRAMING_RTU` |
| `OMB_NEVER` | A time that never comes |
| `OMB_WANT_RECEIVE`, `OMB_WANT_SEND`, `OMB_LISTENER` | Events and the channel for new clients |

## `version.h`

[Header](../include/omnimodbus/version.h)

| Name | Value now |
|---|---|
| `OMB_VERSION_MAJOR`, `OMB_VERSION_MINOR`, `OMB_VERSION_PATCH` | 0, 2, 0 |
| `OMB_VERSION_STRING` | `"0.2.0-beta"` |

The numbers are the same for a pre-release and its final release. Only the text tells them apart.
