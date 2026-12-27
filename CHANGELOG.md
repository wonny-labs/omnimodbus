# Changes

For a developer who updates OmniModbus in a program that already uses it. This page lists what you may have to change, newest version first. No version is released yet, so the first list compares with an earlier state of the same version number.

## 0.2.0-beta, not released

### Every C name has a new prefix

Functions, types, constants and macros start with `omb_` instead of `omnimodbus_`, and with `OMB_` instead of `OMNIMODBUS_`. So `omnimodbus_client_open()` is now `omb_client_open()`. Rename before you make the other changes: the rest of this page uses the new prefix, also for names that are gone. With GNU sed, in the folder of your own C files:

```sh
sed -i -E 's/\bomnimodbus_/omb_/g; s/\bOMNIMODBUS_/OMB_/g' *.c *.h
```

### Names that changed besides the prefix

| Before | Now |
|---|---|
| `omb_tcp_client()`, `omb_tcp_server()` | `omb_tcp_client_init()`, `omb_tcp_server_init()` |
| `omb_serial_linux()`, `omb_serial_zephyr()` | `omb_serial_linux_init()`, `omb_serial_zephyr_init()` |
| `enum omb_serial_mode` and the member `mode` | `enum omb_direction` and the member `direction` |
| `OMB_SERIAL_RS232` | `OMB_DIRECTION_AUTOMATIC` |
| `OMB_SERIAL_RS485` | `OMB_DIRECTION_DRIVER` |
| `OMB_SERIAL_RTS` | `OMB_DIRECTION_LIBRARY` |
| `omb_request_read()`, `omb_request_write_coils()`, `omb_request_write_registers()`, `omb_request_report_server_id()`, `omb_request_mask_write_register()`, `omb_request_write_read_registers()` | `omb_pdu_build_read()`, `omb_pdu_build_write_coils()`, `omb_pdu_build_write_registers()`, `omb_pdu_build_report_server_id()`, `omb_pdu_build_mask_write_register()`, `omb_pdu_build_write_read_registers()` |
| `omb_reply_check()` | `omb_pdu_reply_check()` |
| `omb_server_reply()` | `omb_pdu_answer()` |
| `struct omb_address` | `struct omb_peer_address` |
| `enum omb_order` | `enum omb_byte_order`; the constants `OMB_ORDER_...` stay |
| `reply_gap_ms` of a client, `message_gap_ms` of a server | `byte_gap_ms` |

Only the names changed, not what they do. With GNU sed, after the first command:

```sh
sed -i -E '
s/\bomb_(tcp_client|tcp_server|serial_linux|serial_zephyr)\b/omb_\1_init/g
s/\benum omb_serial_mode\b/enum omb_direction/g
s/\bOMB_SERIAL_RS232\b/OMB_DIRECTION_AUTOMATIC/g
s/\bOMB_SERIAL_RS485\b/OMB_DIRECTION_DRIVER/g
s/\bOMB_SERIAL_RTS\b/OMB_DIRECTION_LIBRARY/g
s/\bomb_request_(read|write_|report_|mask_)/omb_pdu_build_\1/g
s/\bomb_reply_check\b/omb_pdu_reply_check/g
s/\bomb_server_reply\b/omb_pdu_answer/g
s/\bstruct omb_address\b/struct omb_peer_address/g
s/\benum omb_order\b/enum omb_byte_order/g
s/\b(reply|message)_gap_ms\b/byte_gap_ms/g' *.c *.h
```

Change the member `mode` of `struct omb_serial_settings` by hand, because the word is too common for a command.

### What keeps its name

The include paths (`<omnimodbus.h>`, `<omnimodbus/...>`), the CMake target `omnimodbus::omnimodbus`, the CMake options (`OMNIMODBUS_...`), the Zephyr options (`CONFIG_OMNIMODBUS...`) and the names of the programs stay as they are.

### Your program still compiles, but it behaves differently

Check these first, because no compiler finds them all.

- **`omb_client_open()` reports errors.** A port or connection that fails at once gives its error here, and the client is closed. Before, open returned `OMB_OK` and the first request reported the error. Check the result of open. With the setting `reconnect`, the requests [still report it](doc/errors.md#connect-again).
- **An open client refuses another open** with `OMB_ERROR_ALREADY_OPEN`, also when its connection is lost. Before, open replaced the connection. Call `omb_client_close()` first.
- **Set `struct omb_client` to zero** before the first open, for example with `= {0}`. A client with random contents can look open and is then refused.
- **A transport serves one client or server until that is closed.** Another one gets `OMB_ERROR_ALREADY_OPEN`. If you wrote a transport of your own, initialise its `struct omb_transport` with zeros, and let its `open()` return `OMB_ERROR_ALREADY_OPEN` when it is open already; with `OMB_ERROR_ARGUMENT`, a client with `reconnect` would take it for a failure that may pass.
- **A client or server that is not open** returns `OMB_ERROR_NOT_OPEN`, no longer `OMB_ERROR_ARGUMENT`. Look for places that compare with the old result.
- **A server sends each exception code from 1 to 0xFF that your callback returns.** Before, it sent exception 4 for a code above 0x0B. Results above 0xFF still give exception 4.
- **A serial port on Linux is in exclusive use** while it is open. Another program that opens it gets the `errno` value `EBUSY`, also a tool that only listens. The same happens to the library if another program has reserved the port. See [One program for each port](doc/serial-line.md#master).
- **A result can be any exception code from 1 to 0xFF.** Before, a code above 0x0B gave `OMB_ERROR_MALFORMED`. Do not store a result in 8 bits. After such a code, only the manual of the device tells [whether a write was carried out](doc/errors.md#was-the-write-carried-out).
- **Data callbacks return `enum omb_result`,** not `uint8_t`. Some compilers only warn about a callback with the old type. Change it: the server can read a wrong result from it, and then answers a good request with exception 4.

### New calls that can replace your own code

You need not change anything for these.

- **`omb_poll_timeout()`** gives the time-out for your own `poll()`. If you calculate it yourself, check that a deadline far ahead does not become negative when you convert it to `int`: `poll()` can then wait without a limit. [Your own event loop](doc/event-loop.md#your-own-event-loop) shows the call.
- **`closed`** in the settings of a TCP server is called for each client that has lost its connection, and **`omb_server_peer()`** tells [who is connected](doc/server.md#clients).
- **`omb_client_is_connected()`** tells whether the next request needs [a new connection](doc/errors.md#connect-again).

### Your program does not compile any more

Also because of the names [above](#names-that-changed-besides-the-prefix).

| Before | Now |
|---|---|
| `OMB_READ_WRITE_REGISTERS` | `OMB_WRITE_READ_REGISTERS` |
| `OMB_READ_WRITE_REGISTERS_MAX` | `OMB_WRITE_READ_REGISTERS_WRITE_MAX` |
| `reply_ms` in the settings of a server | `send_ms`; the client keeps `reply_ms` |
| `struct omb_tcp_slot` for `omb_tcp_server_init()` | `omb_pollfd` |
| `set_transaction` and `transaction` in a request | Removed. To choose the identifier, build the frame yourself, see [Use your own connection](doc/own-connection.md) |

### You can install the library

`cmake --install` and `find_package(omnimodbus)` work now, see [Install it instead](doc/build.md#install-it-instead). A program that uses `add_subdirectory()` needs no change.
