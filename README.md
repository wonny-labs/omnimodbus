# OmniModbus

OmniModbus is a C99 library for Modbus on Linux and Zephyr. It is for developers whose program reads or writes the data of a Modbus device, or acts as one. This page says what the library can do today and how to start.

**Version 0.2.0-beta.** The features planned for 1.0 are there, the calls can still change, and the tests on real hardware are open; see [Versions](#versions).

**Modbus has no login and no encryption.** Everyone who reaches a server or a serial line can read and change the data. Use it only on a protected network, never directly on the internet.

## What works today

| Role | Linux | Zephyr |
|---|---|---|
| TCP client | yes | yes, 4.4 or later |
| TCP server, for several clients | yes | yes, 4.4 or later |
| RTU master (serial line) | yes | yes, 4.5 |
| RTU slave (serial line) | yes | yes, 4.5 |

- **Function codes:** 1 to 6, 15, 16, 17, 22 and 23. You can add any other code yourself.
- **Not there yet:** a gateway between TCP and a serial line, ASCII mode, and TLS (Modbus Security).
- **Two ways to call it:** blocking calls, one for each request; or steps that do not wait, for your own event loop. [Three waits](doc/user-guide.md#when-a-call-can-wait) remain: the lookup of a host name, once, when you set the address of the server; with TCP on Zephyr, a short wait for a network buffer; and, with a few UART drivers on Zephyr and too few kernel ticks, a wait until the UART has taken a frame.
- **Memory:** your program supplies all of it. The library does not use the heap; on Linux, only the host name lookup of the C library may do so. It starts no thread.
- **Tested so far** with TCP on Linux inside one computer, on simulated serial lines, and with TCP and serial lines on Zephyr 4.5.0, in its simulator and on an emulated Arm Cortex-M3. It is not yet tested with real serial ports, RS-485 or a real Zephyr board.

## Quick start on Linux

You need GCC or Clang, make and CMake 3.20 or later. WSL 2 should work too, but is not tested yet. On Ubuntu or Debian, install the tools first:

```sh
sudo apt install build-essential cmake
```

Build the library, its examples and its tests, in the folder of the library:

```sh
cmake -S . -B build
cmake --build build
```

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

No serial port? [Getting started](doc/getting-started.md#a-serial-line-without-hardware) shows a master and a slave on a simulated line.

## Quick start on Zephyr

You need Linux and a Zephyr environment, version 4.4 or later, in which Zephyr's own examples build, with `ZEPHYR_BASE` set. Build the server for Zephyr's simulator and start it, in the folder of the library:

```sh
cmake -G Ninja -S examples/tcp_server/zephyr -B build-zephyr-server \
      -DBOARD=native_sim/native/64 -DZEPHYR_EXTRA_MODULES="$PWD" \
      -DCONFIG_EXAMPLE_PORT=1502
cmake --build build-zephyr-server
build-zephyr-server/zephyr/zephyr.exe
```

Then use the Linux client from above in a second terminal. The output is the same. [Getting started](doc/getting-started.md#zephyr) also shows the client and a serial line on Zephyr, and what to change for a real board.

## Your first program

This program reads two holding registers, 100 and 101, from a device:

```c
#include <omnimodbus.h>
#include <stdio.h>

int main(void)
{
	struct omnimodbus_tcp tcp;
	struct omnimodbus_client client = {0};
	uint16_t values[2];
	enum omnimodbus_result result = omnimodbus_tcp_client(&tcp, "192.0.2.10", OMNIMODBUS_TCP_PORT);

	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_client_open(&client, &tcp.transport, NULL);
	}
	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_read_holding_registers(&client, OMNIMODBUS_UNIT_TCP, 100, 2, values);
	}
	if (result == OMNIMODBUS_OK) {
		printf("%u %u\n", values[0], values[1]);
	} else {
		fprintf(stderr, "%s\n", omnimodbus_result_text(result));
	}
	omnimodbus_client_close(&client);
	return result == OMNIMODBUS_OK ? 0 : 1;
}
```

Put the library in a folder of your project and add it to your `CMakeLists.txt`:

```cmake
add_subdirectory(omnimodbus)
target_link_libraries(my_program PRIVATE omnimodbus::omnimodbus)
```

## Documentation

| Page | For |
|---|---|
| [Getting started](doc/getting-started.md) | Running the examples and the tests, on Linux and Zephyr |
| [User guide](doc/user-guide.md) | Writing your own client, server, master or slave |
| [API reference](doc/api.md) | Finding a call, a result or a header |
| [Requirements](doc/requirements.md) | What version 1.0 will do |
| [Design](doc/design.md) | How the library works inside, and the plan |
| [Bench tests](doc/bench.md) | Testing on real serial ports, RS-485 and a Zephyr board |
| [Security](SECURITY.md) | Reporting a vulnerability, and what the library cannot protect against |

## Versions

Version numbers follow [Semantic Versioning](https://semver.org). Until 1.0.0, a new version can change the calls.

| Mark | Meaning |
|---|---|
| `alpha` | Usable, but features planned for 1.0 are missing |
| `beta` (now) | All features planned for 1.0 are there |
| `rc` | The tests on real hardware have passed |

Your program can read the version from [`version.h`](include/omnimodbus/version.h).

## Licence

Apache-2.0, see [LICENSE](LICENSE). Modbus is a registered trademark of Schneider Electric USA, Inc. OmniModbus is an independent project.
