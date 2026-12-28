# Examples

For a developer who looks for code to start from. Each example is a small program that the tests build and run. [Getting started](../doc/getting-started.md) shows how to run them.

Each example is one folder. The programs for Linux are in `linux.c`, and those for Zephyr in the folder `zephyr`.

| You want to | Example | Linux | Zephyr |
|---|---|---|---|
| Read or write a device over TCP | [`tcp_client`](tcp_client) writes and reads holding registers | yes | yes |
| Be a device on TCP | [`tcp_server`](tcp_server) serves four clients, with its data in arrays | yes | yes |
| Do the same on a serial line | [`rtu_master`](rtu_master) reads and writes a device, [`rtu_slave`](rtu_slave) is one | yes | yes |
| Offer your program's own variables | [`own_data_server`](own_data_server), a TCP server with its own data functions, which can refuse a write | yes | – |
| Reach the devices on a serial line over TCP | [`gateway`](gateway), a TCP server that forwards reads and writes to a serial line, one at a time | yes | – |
| Keep reading a device that may go away | [`monitor`](monitor), a TCP client with time limits, connecting again, errors, a trace, and a `float` | yes | – |
| Use your own event loop | [`event_loop`](event_loop), a TCP client that does other work while a reply is outstanding; `own_data_server` is a server in such a loop | yes | – |

**To look up a call,** see [`requests`](requests): a TCP client for Linux that sends one request of each kind, for coils, inputs, registers and other function codes. The calls are the same on Zephyr and on a serial line, and so are the data functions in `own_data_server`.

## Copy an example into your project

- **`tcp_client` and `tcp_server`:** `linux.c` is the whole program for Linux, and the folder `zephyr` the whole application for Zephyr.
- **`rtu_master` and `rtu_slave`:** copy the whole folder, because both systems use its `client.c` or `server.c`. `rtu_master` on Zephyr also needs `rtu_slave/zephyr/line.h`.
- **`gateway`:** `linux.c` is the whole program.
- **The others:** copy `linux.c` and [`arguments.h`](arguments.h).

Keep the folders as they are, because the sources include each other with paths such as `../arguments.h`. For Linux, list the `.c` files of the example, in place of `main.c`, in `add_executable()` of the [`CMakeLists.txt` of the first program](../README.md#your-first-program).

**Modbus has no login and no encryption.** Run the servers and the gateway only on a protected network: through the gateway, everyone who reaches it can change the devices on the serial line. The clients, except `monitor` and `event_loop`, can change the registers of a device.
