# API reference of OmniModbus

For a developer who looks for a call, a setting or a result. This page lists what each header has. **The header holds the full contract** of each call: its arguments, limits and results. The [guides](README.md#guides) show how to use the calls.

`#include <omnimodbus.h>` brings in every header that your system has. All names start with `omnimodbus_` or `OMNIMODBUS_`.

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

Most calls that can fail return `enum omnimodbus_result`. **The calls that build a message return its length instead, and 0 when they fail:** `omnimodbus_request_*()`, `omnimodbus_tcp_frame_finish()`, `omnimodbus_rtu_frame_finish()` and `omnimodbus_server_reply()`. `omnimodbus_result_text()` gives a short English text for a result. Do not store a result in 8 bits.

| Value | Name | Meaning |
|---|---|---|
| 0 | `OMNIMODBUS_OK` | Success |
| 1 | `OMNIMODBUS_ILLEGAL_FUNCTION` | Exception: the server does not offer this function code |
| 2 | `OMNIMODBUS_ILLEGAL_DATA_ADDRESS` | Exception: the server does not have this address |
| 3 | `OMNIMODBUS_ILLEGAL_DATA_VALUE` | Exception: a value in the request is not allowed |
| 4 | `OMNIMODBUS_SERVER_DEVICE_FAILURE` | Exception: the server failed |
| 5 | `OMNIMODBUS_ACKNOWLEDGE` | Exception: the server is still working on the request |
| 6 | `OMNIMODBUS_SERVER_DEVICE_BUSY` | Exception: the server is busy |
| 8 | `OMNIMODBUS_MEMORY_PARITY_ERROR` | Exception: the memory of the server is damaged |
| 0x0A | `OMNIMODBUS_GATEWAY_PATH_UNAVAILABLE` | Exception: the gateway cannot forward the request |
| 0x0B | `OMNIMODBUS_GATEWAY_TARGET_FAILED` | Exception: the device behind the gateway did not answer |
| 0x100 | `OMNIMODBUS_ERROR_MALFORMED` | The message has a wrong length or contents |
| 0x101 | `OMNIMODBUS_ERROR_FUNCTION_MISMATCH` | The reply has the function code of another request |
| 0x102 | `OMNIMODBUS_ERROR_PROTOCOL_ID` | TCP: the protocol identifier is not 0 |
| 0x103 | `OMNIMODBUS_ERROR_LENGTH_FIELD` | TCP: the length field is not 2 to 254 |
| 0x104 | `OMNIMODBUS_ERROR_FRAME_TOO_LONG` | Serial line: longer than a frame can be |
| 0x105 | `OMNIMODBUS_ERROR_CHECKSUM` | Serial line: the checksum does not match |
| 0x106 | `OMNIMODBUS_ERROR_UNIT_MISMATCH` | Serial line: the frame is from or for another unit |
| 0x107 | `OMNIMODBUS_ERROR_TIMEOUT` | A time limit has passed |
| 0x108 | `OMNIMODBUS_ERROR_CLOSED` | The peer closed the connection, or there is none any more |
| 0x109 | `OMNIMODBUS_ERROR_SYSTEM` | A system call failed; `system_error` in the transport has the `errno` value |
| 0x10A | `OMNIMODBUS_ERROR_ARGUMENT` | The call itself is wrong, and nothing was sent |
| 0x10B | `OMNIMODBUS_ERROR_BUSY` | A request is still open |
| 0x10C | `OMNIMODBUS_ERROR_NOT_SUPPORTED` | The driver cannot do this |
| 0x10D | `OMNIMODBUS_ERROR_HOST` | The host name was not found |
| 0x10E | `OMNIMODBUS_ERROR_LINE` | Serial line: parity, framing, overrun or a wrong echo |
| 0x200 | `OMNIMODBUS_PENDING` | Not finished yet, and not an error |

Any other value from 1 to 0xFF is an exception code that the specification does not define. Some devices send such codes; look in the manual of the device.

## Function codes

| Code | Client call | Server: callback that it needs |
|---|---|---|
| 1 | `omnimodbus_read_coils()` | `read_bits` |
| 2 | `omnimodbus_read_discrete_inputs()` | `read_bits` |
| 3 | `omnimodbus_read_holding_registers()` | `read_registers` |
| 4 | `omnimodbus_read_input_registers()` | `read_registers` |
| 5 | `omnimodbus_write_coil()` | `write_coils` |
| 6 | `omnimodbus_write_register()` | `write_registers` |
| 15 | `omnimodbus_write_coils()` | `write_coils` |
| 16 | `omnimodbus_write_registers()` | `write_registers` |
| 17 | `omnimodbus_report_server_id()` | `report_server_id` |
| 22 | `omnimodbus_mask_write_register()` | `read_registers` and `write_registers` |
| 23 | `omnimodbus_write_read_registers()` | `read_registers` and `write_registers` |
| Any other from 1 to 127 | `omnimodbus_raw_request()` | `other_function` |

The ready-made tables serve all codes with a name in this table, except 17. Without its callback, a code gets exception 1.

## `client.h`

[Header](../include/omnimodbus/client.h)

| Name | Purpose |
|---|---|
| The calls of [Function codes](#function-codes) | Send one request and wait for the reply |
| `omnimodbus_client_open()` | Starts to connect, or opens the port, and reports what fails at once |
| `omnimodbus_client_close()` | Closes the connection and drops an open request |
| `omnimodbus_client_start()` | Accepts a request for the step form |
| `omnimodbus_client_step()` | Goes on with the open request, without waiting |
| `omnimodbus_client_deadline()` | When to step at the latest |
| `struct omnimodbus_client` | One client; set it to zero before the first open |
| `struct omnimodbus_client_settings` | Settings, see below |
| `struct omnimodbus_request` | A request for `omnimodbus_client_start()` |

In the settings, 0 means the default. Pass `NULL` for all defaults.

| Setting | Default | Meaning |
|---|---|---|
| `connect_ms` | 5000 | TCP: time for one attempt to connect |
| `reply_ms` | 1000 | From the end of the request to the first byte of the reply |
| `reply_gap_ms` | no limit | TCP: from one byte of a reply to the next |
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
| `omnimodbus_server_open()` | Starts to listen, or opens the port |
| `omnimodbus_server_close()` | Closes all connections and stops listening |
| `omnimodbus_server_run()` | Waits until there is something to do, then does one step |
| `omnimodbus_server_step()` | Serves what has arrived, without waiting |
| `omnimodbus_server_deadline()` | When to step at the latest |
| `omnimodbus_table_callbacks` | Ready-made callbacks for data in arrays |
| `struct omnimodbus_tables` | The four arrays, each with its start address and length: `struct omnimodbus_bit_table`, `struct omnimodbus_register_table` |
| `struct omnimodbus_server` | One server; set it to zero before the first open |
| `struct omnimodbus_server_connection` | Memory for one client, or for the serial line |
| `struct omnimodbus_server_settings` | Settings, see below |

In the settings, 0 means the default. `callbacks`, `connections` and `connection_count` are always needed, and `unit` on a serial line.

| Setting | Default | Meaning |
|---|---|---|
| `callbacks`, `context` | – | The data, and a pointer for the callbacks and for `accept`, `begin` and `end` |
| `connections`, `connection_count` | – | Memory for the clients, and how many can be connected at the same time |
| `unit` | – | Serial line: the unit of this slave, 1 to `unit_max` |
| `unit_max` | 247 | Serial line: the highest unit that this slave may have, up to 255 |
| `request_age_ms` | 500 | Serial line: how old a request may be when its reply begins |
| `accept` | every client | TCP: whether a new client may connect |
| `begin`, `end` | none | Called around each request, for a lock |
| `message_gap_ms` | no limit | TCP: from one byte of a request to the next |
| `whole_message_ms` | 5000 | TCP: from the first to the last byte of a request |
| `send_ms` | 5000 | Time to send a reply: for a TCP client to take it, or for the serial driver to send it |
| `idle_ms` | never | TCP: closes a connection without a request for this time |
| `replace_idle_ms` | 60000 | TCP: how long a connection must be idle before a new client can take its place |
| `trace`, `trace_context` | none | A function that gets each frame |

## `tcp.h`

[Header](../include/omnimodbus/tcp.h). On Zephyr, a call can [wait for a short time](event-loop.md#exception-2-tcp-on-zephyr-without-a-free-network-buffer).

| Name | Purpose |
|---|---|
| `omnimodbus_tcp_client()` | Stores the address of a server. It [waits](event-loop.md#exception-1-the-lookup-of-a-host-name) if it must look up a name |
| `omnimodbus_tcp_server()` | Stores the address on which a server listens |
| `omnimodbus_tcp_port()` | The port on which a server listens now |
| `omnimodbus_tcp_poll_entries()` | What to wait for, for your own `poll()` |
| `struct omnimodbus_tcp` | The connection; give its member `transport` to the open call |
| `omnimodbus_pollfd` | An entry of `poll()`, or of `zsock_poll()` on Zephyr. A server needs memory for one for each client, and one more |
| `OMNIMODBUS_TCP_PORT` | 502 |
| `OMNIMODBUS_UNIT_TCP` | 255, the unit of a device that is connected directly by TCP |
| `OMNIMODBUS_TCP_ADDRESSES` | How many addresses of a host name are kept: 4 |

## `serial_linux.h`

[Header](../include/omnimodbus/serial_linux.h)

| Name | Purpose |
|---|---|
| `omnimodbus_serial_linux()` | Copies the name of the port and its settings |
| `omnimodbus_serial_poll_entries()` | What to wait for, for your own `poll()` |
| `struct omnimodbus_serial` | The port; give its member `transport` to the open call |
| `struct omnimodbus_serial_settings` | Settings, see below |
| `OMNIMODBUS_SERIAL_DEVICE_SIZE` | 256: the longest name of a device, with the zero at its end |

In the settings, 0 means the default. Pass `NULL` for all defaults. There are always 8 data bits.

| Setting | Default | Meaning |
|---|---|---|
| `baud` | 19200 | Any rate that the driver accepts |
| `parity` | `OMNIMODBUS_PARITY_EVEN` | Also `OMNIMODBUS_PARITY_ODD`, `OMNIMODBUS_PARITY_NONE` |
| `stop_bits` | 1 | 1 or 2 |
| `mode` | `OMNIMODBUS_SERIAL_RS232` | [Who switches the direction](serial-line.md#which-mode-for-rs-485) of an RS-485 transceiver: nobody or the adapter. `OMNIMODBUS_SERIAL_RS485`: the driver, with RTS. `OMNIMODBUS_SERIAL_RTS`: the library |
| `rts_on_send` | `OMNIMODBUS_RTS_UNCHANGED` | The level of RTS while the port sends: `OMNIMODBUS_RTS_HIGH`, `OMNIMODBUS_RTS_LOW` |
| `rts_before_ms`, `rts_after_ms` | as the driver has them, or 0 | Delays around the sent bytes |
| `set_direction`, `direction_context` | none | Only for `OMNIMODBUS_SERIAL_RTS`: your function that switches in place of RTS |
| `silence_us` | 3.5 characters, or 1750 above 19200 baud | The silence that ends a frame |
| `piece_gap_ms` | 20 | The longest delay that the adapter or driver adds inside a frame |
| `local_echo` | off | The line returns the sent bytes |
| `ignores_baud` | off | The line is faster than the baud rate, as with simulators, `socat` and devices with a USB port of their own; only with `OMNIMODBUS_SERIAL_RS232` |

## `serial_zephyr.h`

[Header](../include/omnimodbus/serial_zephyr.h). It needs `CONFIG_OMNIMODBUS_SERIAL`, which is on when `CONFIG_UART_INTERRUPT_DRIVEN` is. With a few UART drivers, the step that sends can [wait](event-loop.md#exception-3-a-serial-line-on-zephyr-with-a-pl011-or-ambiq-uart).

| Name | Purpose |
|---|---|
| `omnimodbus_serial_zephyr()` | Stores the UART and its settings |
| `omnimodbus_serial_poll_entries()` | What to wait for, for your own `zsock_poll()`; only with `CONFIG_OMNIMODBUS_SERIAL_POLL` |
| `struct omnimodbus_serial` | The port; give its member `transport` to the open call |
| `struct omnimodbus_serial_settings` | Settings, see below |

The settings `baud`, `parity`, `stop_bits`, `silence_us` and `local_echo` are those of [`serial_linux.h`](#serial_linuxh). These differ:

| Setting | Default | Meaning |
|---|---|---|
| `mode` | `OMNIMODBUS_SERIAL_RS232` | The UART driver does not switch the direction; use this also with the two pins below. `OMNIMODBUS_SERIAL_RS485`: the UART driver switches it |
| `driver_enable`, `receiver_enable` | no pin | RS-485: the pins with which the library switches the transceiver |
| `piece_gap_ms` | 0 | The longest delay that the UART adds inside a frame |

## `convert.h`

[Header](../include/omnimodbus/convert.h). The order is `OMNIMODBUS_ORDER_ABCD`, `OMNIMODBUS_ORDER_BADC`, `OMNIMODBUS_ORDER_CDAB` or `OMNIMODBUS_ORDER_DCBA`.

| Name | Purpose |
|---|---|
| `omnimodbus_get_uint32()`, `omnimodbus_set_uint32()` | A number of 32 bits in two registers |
| `omnimodbus_get_uint64()`, `omnimodbus_set_uint64()` | A number of 64 bits in four registers |
| `omnimodbus_get_float()`, `omnimodbus_set_float()` | A `float` in two registers |
| `omnimodbus_get_bit()`, `omnimodbus_set_bit()` | One bit of an array of coils or discrete inputs |

## `pdu.h`

[Header](../include/omnimodbus/pdu.h). Nothing here waits or uses a connection.

| Name | Purpose |
|---|---|
| `omnimodbus_result_text()` | A text for a result |
| `omnimodbus_request_read()` | Builds a request with code 1 to 4 |
| `omnimodbus_request_write_coils()` | The same for codes 5 and 15 |
| `omnimodbus_request_write_registers()` | The same for codes 6 and 16 |
| `omnimodbus_request_report_server_id()` | The same for code 17 |
| `omnimodbus_request_mask_write_register()` | The same for code 22 |
| `omnimodbus_request_write_read_registers()` | The same for code 23 |
| `omnimodbus_reply_check()` | Checks a reply against its request and finds the data in it |
| `omnimodbus_copy_bits()`, `omnimodbus_get_registers()` | Copy the data of a reply |
| `omnimodbus_server_reply()` | Answers a request with your callbacks |
| `struct omnimodbus_server_callbacks` | The data functions of a server |
| `struct omnimodbus_access` | What each callback gets: context, unit and address of the client |
| `struct omnimodbus_address` | The address of a TCP client |
| `enum omnimodbus_function`, `enum omnimodbus_table` | Names for function codes and for the four tables |

| Limit of one request | Value |
|---|---|
| `OMNIMODBUS_READ_BITS_MAX` | 2000 |
| `OMNIMODBUS_WRITE_BITS_MAX` | 1968 |
| `OMNIMODBUS_READ_REGISTERS_MAX` | 125 |
| `OMNIMODBUS_WRITE_REGISTERS_MAX` | 123 |
| `OMNIMODBUS_WRITE_READ_REGISTERS_WRITE_MAX` (registers that code 23 writes) | 121 |
| `OMNIMODBUS_PDU_MAX` | 253 bytes |

`OMNIMODBUS_BITS_TO_BYTES()` gives the size of an array for a number of bits. `OMNIMODBUS_EXCEPTION_FLAG` marks the function code of an exception reply.

## `tcp_frame.h`

[Header](../include/omnimodbus/tcp_frame.h). Nothing here waits or uses a socket.

| Name | Purpose |
|---|---|
| `omnimodbus_tcp_frame_finish()` | Writes the header in front of a PDU |
| `omnimodbus_tcp_decode()` | Collects frames from received bytes |
| `omnimodbus_tcp_decoder_missing()` | How many bytes the current step still needs |
| `omnimodbus_tcp_reply_matches()` | Whether a reply belongs to a request |
| `struct omnimodbus_tcp_decoder`, `struct omnimodbus_tcp_frame` | The decoder of one connection, and a frame |
| `OMNIMODBUS_TCP_HEADER_LENGTH`, `OMNIMODBUS_TCP_FRAME_MAX` | 7 and 260 bytes |

## `rtu_frame.h`

[Header](../include/omnimodbus/rtu_frame.h). Nothing here waits or uses a serial port.

| Name | Purpose |
|---|---|
| `omnimodbus_rtu_frame_finish()` | Adds the unit and the checksum to a PDU |
| `omnimodbus_rtu_reply_check()` | Master: checks a received frame |
| `omnimodbus_rtu_reply_missing()` | Master: how many bytes the reply still needs, or `OMNIMODBUS_RTU_LENGTH_UNKNOWN` |
| `omnimodbus_rtu_next_request()` | Slave: finds the request for its unit in the received bytes |
| `struct omnimodbus_rtu_request` | A request that was found |
| `enum omnimodbus_rtu_line` | How long the line has been silent: `OMNIMODBUS_RTU_ACTIVE`, `OMNIMODBUS_RTU_SILENT`, `OMNIMODBUS_RTU_PAUSED` |
| `OMNIMODBUS_RTU_BROADCAST`, `OMNIMODBUS_RTU_UNIT_MAX` | Units 0 and 247 |
| `OMNIMODBUS_RTU_HEADER_LENGTH`, `OMNIMODBUS_RTU_CRC_LENGTH`, `OMNIMODBUS_RTU_FRAME_MAX` | 1, 2 and 256 bytes |

## `transport.h`

[Header](../include/omnimodbus/transport.h). You need this header only for a trace, for your own event loop, or to write a transport.

| Name | Purpose |
|---|---|
| `struct omnimodbus_transport` | A connection or line. `system_error` has the `errno` value behind the last `OMNIMODBUS_ERROR_SYSTEM`; `step_us` says when the transport itself needs a step |
| `struct omnimodbus_transport_ops` | The functions of a transport |
| `struct omnimodbus_received` | What a transport received |
| `struct omnimodbus_trace_event` | One frame, for the function `trace` in the settings |
| `enum omnimodbus_framing` | `OMNIMODBUS_FRAMING_TCP` or `OMNIMODBUS_FRAMING_RTU` |
| `OMNIMODBUS_NEVER` | A time that never comes |
| `OMNIMODBUS_WANT_RECEIVE`, `OMNIMODBUS_WANT_SEND`, `OMNIMODBUS_LISTENER` | Events and the channel for new clients |

## `version.h`

[Header](../include/omnimodbus/version.h)

| Name | Value now |
|---|---|
| `OMNIMODBUS_VERSION_MAJOR`, `OMNIMODBUS_VERSION_MINOR`, `OMNIMODBUS_VERSION_PATCH` | 0, 2, 0 |
| `OMNIMODBUS_VERSION_STRING` | `"0.2.0-beta"` |

The numbers are the same for a pre-release and its final release. Only the text tells them apart.
