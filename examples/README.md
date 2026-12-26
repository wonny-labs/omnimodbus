# Examples

For a developer who looks for code to start from. Each example is a small program that the tests build and run. [Getting started](../doc/getting-started.md) shows how to run them.

| Example | Shows | Linux | Zephyr |
|---|---|---|---|
| [`tcp_client`](tcp_client) | A TCP client that writes and reads holding registers | yes | yes |
| [`tcp_server`](tcp_server) | A TCP server for four clients, with its data in arrays | yes | yes |
| [`rtu_master`](rtu_master) | The same as `tcp_client` on a serial line | yes | yes |
| [`rtu_slave`](rtu_slave) | The same as `tcp_server` on a serial line | yes | yes |
| [`requests`](requests) | A TCP client with one request of each kind: coils, inputs, registers and other function codes | yes | – |
| [`monitor`](monitor) | A TCP client that goes on when the device is away: time limits, connecting again, errors, a trace, and a `float` | yes | – |
| [`machine`](machine) | A TCP server with its own data functions, and an event loop that it shares with other work | yes | – |

The client calls in `requests` and the data functions in `machine` are the same on Zephyr and on a serial line.

In the first four, the Modbus part is the same source for both systems and for both kinds of connection: `tcp_client/client.c` and `tcp_server/server.c`. The programs for Linux are in `linux.c`, and those for Zephyr in the folder `zephyr`.

**Modbus has no login and no encryption.** Run the servers only on a protected network. The clients, except `monitor`, can change the registers of a device.
