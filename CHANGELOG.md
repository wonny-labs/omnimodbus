# Changes

For a developer who updates OmniModbus in a program that already uses it. This page lists what you may have to change, newest version first. No version is released yet, so the first list compares with an earlier state of the same version number.

## 0.2.0-beta, not released

### Your program still compiles, but it behaves differently

Check these first, because no compiler finds them all.

- **`omnimodbus_client_open()` reports errors.** A port or connection that fails at once gives its error here, and the client is closed. Before, open returned `OMNIMODBUS_OK` and the first request reported the error. Check the result of open. With the setting `reconnect`, the requests [still report it](doc/errors.md#connect-again).
- **An open client refuses another open** with `OMNIMODBUS_ERROR_ARGUMENT`, also when its connection is lost. Before, open replaced the connection. Call `omnimodbus_client_close()` first.
- **Set `struct omnimodbus_client` to zero** before the first open, for example with `= {0}`. A client with random contents can look open and is then refused.
- **A transport serves one client or server until that is closed.** Another one gets `OMNIMODBUS_ERROR_ARGUMENT`. If you wrote a transport of your own, initialise its `struct omnimodbus_transport` with zeros.
- **A result can be any exception code from 1 to 0xFF.** Before, a code above 0x0B gave `OMNIMODBUS_ERROR_MALFORMED`. Do not store a result in 8 bits. After such a code, only the manual of the device tells [whether a write was carried out](doc/errors.md#was-the-write-carried-out).
- **Data callbacks return `enum omnimodbus_result`,** not `uint8_t`. Some compilers only warn about a callback with the old type. Change it: the server can read a wrong result from it, and then answers a good request with exception 4.

### Your program does not compile any more

| Before | Now |
|---|---|
| `OMNIMODBUS_READ_WRITE_REGISTERS` | `OMNIMODBUS_WRITE_READ_REGISTERS` |
| `OMNIMODBUS_READ_WRITE_REGISTERS_MAX` | `OMNIMODBUS_WRITE_READ_REGISTERS_WRITE_MAX` |
| `reply_ms` in the settings of a server | `send_ms`; the client keeps `reply_ms` |
| `struct omnimodbus_tcp_slot` for `omnimodbus_tcp_server()` | `omnimodbus_pollfd` |
| `set_transaction` and `transaction` in a request | Removed. To choose the identifier, build the frame yourself, see [Use your own connection](doc/own-connection.md) |
