# Changes

For a developer who updates OmniModbus in a program that already uses it. This page lists what you may have to change, newest version first. No version is released yet, so the first list compares with an earlier state of the same version number.

## 0.2.0-beta, not released

### Every C name has a new prefix

Functions, types, constants and macros start with `omb_` instead of `omnimodbus_`, and with `OMB_` instead of `OMNIMODBUS_`. So `omnimodbus_client_open()` is now `omb_client_open()`. Rename before you make the other changes: the rest of this page uses the new prefix, also for names that are gone. With GNU sed, in the folder of your own C files:

```sh
sed -i -E 's/\bomnimodbus_/omb_/g; s/\bOMNIMODBUS_/OMB_/g' *.c *.h
```

The include paths (`<omnimodbus.h>`, `<omnimodbus/...>`), the CMake target `omnimodbus::omnimodbus`, the CMake options (`OMNIMODBUS_...`), the Zephyr options (`CONFIG_OMNIMODBUS...`) and the names of the programs stay as they are.

### Your program still compiles, but it behaves differently

Check these first, because no compiler finds them all.

- **`omb_client_open()` reports errors.** A port or connection that fails at once gives its error here, and the client is closed. Before, open returned `OMB_OK` and the first request reported the error. Check the result of open. With the setting `reconnect`, the requests [still report it](doc/errors.md#connect-again).
- **An open client refuses another open** with `OMB_ERROR_ARGUMENT`, also when its connection is lost. Before, open replaced the connection. Call `omb_client_close()` first.
- **Set `struct omb_client` to zero** before the first open, for example with `= {0}`. A client with random contents can look open and is then refused.
- **A transport serves one client or server until that is closed.** Another one gets `OMB_ERROR_ARGUMENT`. If you wrote a transport of your own, initialise its `struct omb_transport` with zeros.
- **A result can be any exception code from 1 to 0xFF.** Before, a code above 0x0B gave `OMB_ERROR_MALFORMED`. Do not store a result in 8 bits. After such a code, only the manual of the device tells [whether a write was carried out](doc/errors.md#was-the-write-carried-out).
- **Data callbacks return `enum omb_result`,** not `uint8_t`. Some compilers only warn about a callback with the old type. Change it: the server can read a wrong result from it, and then answers a good request with exception 4.

### New calls that can replace your own code

You need not change anything for these.

- **`omb_poll_timeout()`** gives the time-out for your own `poll()`. If you calculate it yourself, check that a deadline far ahead does not become negative when you convert it to `int`: `poll()` can then wait without a limit. [Your own event loop](doc/event-loop.md#your-own-event-loop) shows the call.
- **`closed`** in the settings of a TCP server is called for each client that has lost its connection, and **`omb_server_peer()`** tells [who is connected](doc/server.md#clients).
- **`omb_client_is_connected()`** tells whether the next request needs [a new connection](doc/errors.md#connect-again).

### Your program does not compile any more

| Before | Now |
|---|---|
| `OMB_READ_WRITE_REGISTERS` | `OMB_WRITE_READ_REGISTERS` |
| `OMB_READ_WRITE_REGISTERS_MAX` | `OMB_WRITE_READ_REGISTERS_WRITE_MAX` |
| `reply_ms` in the settings of a server | `send_ms`; the client keeps `reply_ms` |
| `struct omb_tcp_slot` for `omb_tcp_server()` | `omb_pollfd` |
| `set_transaction` and `transaction` in a request | Removed. To choose the identifier, build the frame yourself, see [Use your own connection](doc/own-connection.md) |

### You can install the library

`cmake --install` and `find_package(omnimodbus)` work now, see [Install it instead](doc/build.md#install-it-instead). A program that uses `add_subdirectory()` needs no change, unless its project sets `BUILD_SHARED_LIBS`:

- A program that is not built with CMake can find the installed library with [`pkg-config`](doc/build.md#without-cmake).
- **`-DBUILD_SHARED_LIBS=ON` gives a [shared library](doc/build.md#shared-library).** Before, the library was always static. If your project sets this option and adds the library with `add_subdirectory()`, the library is now shared too, and your program needs it when it starts.
