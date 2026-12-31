# OmniModbus

OmniModbus is a C99 library for Modbus on Linux and Zephyr. It is for developers whose program reads or writes the data of a Modbus device, or acts as one. Its functions, types and constants start with `omb_` or `OMB_`, which is short for OmniModbus.

**Version 0.2.0-beta.** The features planned for 1.0 are there, the calls can still change, and the tests on real hardware are open; see [Versions](#versions).

**Modbus has no login and no encryption.** Everyone who reaches a server or a serial line can read and change the data. Use it only on a protected network, never directly on the internet.

## What works today

| Role | Linux | Zephyr |
|---|---|---|
| TCP client | yes | yes, 4.4 or later |
| TCP server, for several clients | yes | yes, 4.4 or later |
| RTU (Remote Terminal Unit) master, on a serial line | yes | yes, 4.5 |
| RTU slave, on a serial line | yes | yes, 4.5 |

- **Function codes:** 1 to 6, 15, 16, 17, 22 and 23. You can add any other code yourself.
- **Two ways to call it:** blocking calls, one for each request; or steps for your own event loop, which do not wait, with [three exceptions](doc/event-loop.md#when-a-call-can-wait).
- **Your program supplies all memory.** The library does not use the heap and starts no thread. On Linux, only the host name lookup of the C library may use the heap.
- **Not there yet:** a gateway between TCP and a serial line as a part of the library (an [example](examples/gateway/linux.c) forwards reads and writes), ASCII mode, and TLS (Modbus Security).
- **Tested so far** with TCP on Linux inside one computer (x86-64, and 32-bit Arm in an emulator, each with glibc and musl), on simulated serial lines, and with TCP and serial lines on Zephyr 4.5.0, in its simulator and on an emulated Arm Cortex-M3. It is not yet tested with real serial ports, RS-485 or a real Zephyr board.

## Quick start on Linux

You need GCC or Clang, make and CMake 3.20 or later. WSL 2 should work too, but is not tested yet. On Ubuntu or Debian, install the tools first:

```sh
sudo apt install build-essential cmake git
```

Get the source and go to its folder:

```sh
git clone https://github.com/wonny-labs/omnimodbus.git
cd omnimodbus
```

Build the library, its examples and its tests:

```sh
cmake -S . -B build
cmake --build build
```

Run the tests:

```sh
ctest --test-dir build
```

It shows the result of each test. At the end it says how many of them passed, and it names those that failed.

Start the example server. Ctrl-C ends it:

```sh
build/examples/omnimodbus_tcp_server -p 1502 127.0.0.1
```

In a second terminal, write three registers from address 10 on and read them back:

```sh
build/examples/omnimodbus_tcp_client -p 1502 -a 10 127.0.0.1 11 22 33
```

The client prints:

```text
10: 11
11: 22
12: 33
```

A [development container](doc/build.md#development-container) has the compilers, the Zephyr tools and the test programs, if you prefer not to install them. On x86-64 it can also have [J-Link](doc/build.md#j-link) for flashing boards (not tried).

## Choose a path

The calls are the same on both systems. Take the path of the system on which your program runs.

| | Linux | Zephyr |
|---|---|---|
| First success | The quick start above | [A server in Zephyr's simulator](doc/getting-started.md#zephyr); no board is needed |
| A serial line without hardware | [A master and a slave on a simulated line](doc/getting-started.md#a-serial-line-without-hardware) | [The same with Zephyr](doc/getting-started.md#a-serial-line-on-zephyr) |
| Add it to your program | [CMake](doc/build.md#cmake) | [Zephyr module](doc/build.md#zephyr) |
| Then | [Write a client](doc/client.md) or [a server](doc/server.md) | The same two pages, and [what differs on Zephyr](doc/zephyr.md) |

## Your first program

This program reads two holding registers, 100 and 101, from a device:

```c
#include <omnimodbus.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
	struct omb_tcp tcp;
	struct omb_client client = {0};
	uint16_t values[2];
	enum omb_result result = omb_tcp_client_init(&tcp, "192.0.2.10", OMB_TCP_PORT);

	if (result == OMB_OK) {
		result = omb_client_open(&client, &tcp.transport, NULL);
	}
	if (result == OMB_OK) {
		result = omb_read_holding_registers(&client, OMB_UNIT_TCP, 100, 2, values);
	}
	if (result == OMB_OK) {
		printf("%u %u\n", values[0], values[1]);
	} else {
		fprintf(stderr, "%s\n", omb_result_text(result));
	}
	if (result == OMB_ERROR_SYSTEM) {
		/* For example that nobody listens at this address. */
		fprintf(stderr, "%s\n", strerror(tcp.transport.system_error));
	}
	omb_client_close(&client);
	return result == OMB_OK ? 0 : 1;
}
```

To build it, save the program as `main.c` in a folder of your project, and put the library in the folder `omnimodbus` inside it. This is the whole `CMakeLists.txt` of the project:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_program C)

add_subdirectory(omnimodbus)

add_executable(my_program main.c)
target_link_libraries(my_program PRIVATE omnimodbus::omnimodbus)
```

```sh
cmake -S . -B build
cmake --build build
build/my_program
```

`192.0.2.10` is a placeholder; give the address of your device. To use the [example server](#quick-start-on-linux) on the same computer instead, change three things in the program:

- the address `192.0.2.10` to `127.0.0.1`;
- the port `OMB_TCP_PORT` to `1502`;
- the first register `100` to `10`, because the example server has only the addresses 0 to 99.

With a freshly started example server, the program then prints `100 110`.

## Where to read next

| You want to | Read |
|---|---|
| Find an example to start from | [Examples](examples/README.md) |
| Read and write the data of a device | [Write a client](doc/client.md) |
| Offer data to clients | [Write a server](doc/server.md) |
| Write a master or slave, or use RS-485 | [Use a serial line](doc/serial-line.md) |
| Go on after a time-out or a lost connection | [Handle errors](doc/errors.md) |
| Find out why it does not work | [Troubleshooting](doc/errors.md#troubleshooting) |
| Look up a call, a setting or a result | [API reference](doc/api.md) |
| See everything, also the design and the open points | [Documentation map](doc/README.md) |

## Versions

Version numbers follow [Semantic Versioning](https://semver.org). Until 1.0.0, a new version can change the calls; [CHANGELOG.md](CHANGELOG.md) says what to change in your program.

| Mark | Meaning |
|---|---|
| `alpha` | Usable, but features planned for 1.0 are missing |
| `beta` (now) | All features planned for 1.0 are there |
| `rc` | The tests on real hardware have passed |

Your program can read the version from [`version.h`](include/omnimodbus/version.h).

## Contributing

Ask a question or report a fault as an issue on GitHub. Read [CONTRIBUTING.md](CONTRIBUTING.md) before you change something, and [SECURITY.md](SECURITY.md) to report a vulnerability in private.

## Licence

Apache-2.0, see [LICENSE](LICENSE). Modbus is a registered trademark of Schneider Electric USA, Inc. OmniModbus is an independent project.
