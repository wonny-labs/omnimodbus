# omnimodbus

omnimodbus is a C library for Modbus, for developers of a Modbus client or server on TCP, or of a master or slave on a serial line. This page says what the library does and how to build, use and test it.

There are two ways to use it:

- **The client and the server**: a client for TCP or as the master of a serial line (RTU), with one call for each request, and a server for TCP or as a slave on a serial line, for arrays or for your own functions. TCP runs on Linux and Zephyr. The serial line runs on Linux; Zephyr follows in a later release.
- **The codec**, for all other cases: it turns bytes into Modbus requests and replies, and back. Your code does the input and output. This part needs only a C99 compiler and `memcpy()`, `memcmp()` and `memset()`, and it also works as a Zephyr module.

The library starts no thread and allocates no memory; only the lookup of a host name by the C library may use the heap. A call waits only if you use its blocking form; TCP on Zephyr has [one exception](#short-waits-on-zephyr). **Modbus has no login and no encryption**: everyone who reaches a server or a serial line can read and change the data. Use it only on a protected network, never directly on the internet. [`SECURITY.md`](SECURITY.md) says how to report a vulnerability.

| Header | Contents |
|---|---|
| [`client.h`](include/omnimodbus/client.h) | The client: blocking calls, and steps for your own event loop |
| [`server.h`](include/omnimodbus/server.h) | The server, for several clients on TCP or as a slave on a serial line: a blocking call, and steps for your own event loop. Also ready-made tables for data in arrays |
| [`tcp.h`](include/omnimodbus/tcp.h) | TCP connections for client and server, on the sockets of POSIX or Zephyr |
| [`serial_linux.h`](include/omnimodbus/serial_linux.h) | The serial port of an RTU master or slave on Linux, with RS-485 |
| [`transport.h`](include/omnimodbus/transport.h) | The interface between client or server and the connection. Implement it to use another medium |
| [`pdu.h`](include/omnimodbus/pdu.h) | The protocol data unit (PDU), the part of a message that is the same on TCP and on a serial line: build a request, check a reply, answer a request. Also the results of all calls and their texts |
| [`tcp_frame.h`](include/omnimodbus/tcp_frame.h) | Frames on TCP: write the header, and collect the frames from the received bytes of one connection |
| [`rtu_frame.h`](include/omnimodbus/rtu_frame.h) | Frames on a serial line in RTU (remote terminal unit) mode, for master and slave: add the unit and the checksum, check a received reply, and find the request in the received bytes |
| [`convert.h`](include/omnimodbus/convert.h) | Numbers of 32 and 64 bits and `float` in registers, in the four usual byte orders, and single bits |

The headers hold the full contract of each function. `#include <omnimodbus.h>` brings in every header that your system has; a CMake build that leaves a part out then fails at link time only if you use that part. ASCII mode is not supported.

## Function codes

| Codes | Client: request and reply check | Server |
|---|---|---|
| 1, 2, 3, 4 (read), 5, 6 (write one), 15, 16 (write several) | yes | yes |
| 17 (report server ID), 22 (mask write register), 23 (read and write registers) | yes | yes |
| Any other from 1 to 127 | `omnimodbus_raw_request()` sends any request PDU; you check the data in the reply | by your callback `other_function`; without it, answered with exception 1 |

## Try it on Linux

This should also work in WSL 2, for example with Ubuntu 22.04 or later, but it is not tested there yet. It needs GCC, make and CMake 3.20 or later:

```sh
sudo apt install build-essential cmake
sh scripts/test-linux.sh
```

The script builds everything in `build-linux/` and runs all tests, once without and once with optimisation. Then it runs the server example and the client example against each other on `127.0.0.1`, and the examples of a serial slave and a serial master on a simulated line. No serial port is needed: two pseudo terminals, which are serial ports inside the system, take its place. The script needs no root and installs nothing. It says `All tests passed.` at the end; after a failure, it names the step and returns an error. With `-s`, it also looks for memory errors and undefined behaviour, and builds in `build-linux-sanitizers/`. If you install `libmodbus-dev` first, it also tests the TCP client, the TCP server, the serial master and the serial slave against libmodbus.

Then try the TCP examples by hand. Start the server in one terminal; Ctrl-C ends it:

```sh
build-linux/Release/examples/omnimodbus_tcp_server -p 1502 127.0.0.1
```

Start the client in a second one:

```sh
build-linux/Release/examples/omnimodbus_tcp_client -p 1502 -a 10 127.0.0.1 11 22 33
```

The client writes the three values to the holding registers 10 to 12, reads them back and prints them. Without values, it only reads. With the address of a real device and without `-p`, it uses port 502. **Values change the registers of the device.**

The server has 100 values in each table and listens only on the address that you give. With `127.0.0.1`, only programs on the same computer reach it. In WSL 2, run both programs inside WSL.

For a serial line, use three terminals. The program in the first one is the line. It prints its two ends, for example `serial line between /dev/pts/5 and /dev/pts/6`:

```sh
build-linux/Release/tests/omnimodbus_pty_pair
```

Give one end to the slave, in the second terminal. It is unit 1 and has 100 values in each table:

```sh
build-linux/Release/examples/omnimodbus_rtu_slave -P none /dev/pts/5
```

Give the other end to the master, in the third terminal:

```sh
build-linux/Release/examples/omnimodbus_rtu_master -P none -a 10 /dev/pts/6 11 22 33
```

`-P none` switches the parity off, because pseudo terminals of Linux have none. The first program also delays the bytes as a real line does. Other programs that join two pseudo terminals, such as `socat`, do not. The slave then answers sooner than any real slave could, and the master drops the reply; `-b 115200` for both is enough for short requests, but not for long ones.

For a real device, use its port, such as `/dev/ttyUSB0`, and the settings of the device: `-b` for the baud rate, `-P` for the parity, `-s` for the stop bits and `-u` for the unit. A user often needs a right for the port; on Ubuntu, the group `dialout` has it. WSL 2 has no `/dev/ttyUSB0` until the USB adapter is passed through from Windows to WSL (not verified). This version was tested on pseudo terminals only, not yet with real serial ports or RS-485.

## Add it to a build

**CMake, without Zephyr.** Add the folder and link the target:

```cmake
add_subdirectory(omnimodbus)
target_link_libraries(my_program PRIVATE omnimodbus::omnimodbus)
```

**Zephyr.** Add the folder as a module, in the west manifest or with `-DZEPHYR_EXTRA_MODULES=<absolute path>`, and set `CONFIG_OMNIMODBUS=y`. The library does not use Zephyr's own Modbus stack (`CONFIG_MODBUS`); the two have different names, so that one image can hold both.

**Leave parts out.** The codec is always there. All other parts are there too, unless you switch them off:

| Part | CMake | Zephyr |
|---|---|---|
| Client, also the serial master | `-DOMNIMODBUS_CLIENT=OFF` | `CONFIG_OMNIMODBUS_CLIENT=n` |
| Server, also the serial slave | `-DOMNIMODBUS_SERVER=OFF` | `CONFIG_OMNIMODBUS_SERVER=n` |
| TCP connections | `-DOMNIMODBUS_TCP=OFF` | `CONFIG_OMNIMODBUS_TCP=n`; it also needs `CONFIG_NET_SOCKETS` |
| Serial port of Linux | `-DOMNIMODBUS_SERIAL=OFF` | not available yet |

The tests and examples for Linux need all parts.

## Zephyr

The client and the server for TCP work as on Linux, with the same calls. They use Zephyr's own socket calls, so your program does not need `CONFIG_POSIX_API`. **TCP needs Zephyr 4.4 or later**; an older version gives an error in the build, unless you leave TCP out with `CONFIG_OMNIMODBUS_TCP=n`. It is tested with Zephyr 4.5.0, in Zephyr's simulator and on an emulated Arm Cortex-M3, but not yet on a real board.

### Try the examples

You need Linux and a Zephyr environment in which Zephyr's own examples build, with `ZEPHYR_BASE` set. First build the examples for Linux, as in [Try it on Linux](#try-it-on-linux). Then build the server for the simulator and start it, in the folder of the library; Ctrl-C ends it:

```sh
cmake -G Ninja -S examples/tcp_server/zephyr -B build-zephyr-server \
      -DBOARD=native_sim/native/64 -DZEPHYR_EXTRA_MODULES="$PWD" \
      -DCONFIG_EXAMPLE_PORT=1502
cmake --build build-zephyr-server
build-zephyr-server/zephyr/zephyr.exe
```

Use the client for Linux in a second terminal:

```sh
build-linux/Release/examples/omnimodbus_tcp_client -p 1502 -a 10 127.0.0.1 11 22 33
```

For the other direction, start the server for Linux in place of the one for Zephyr, and then the client for Zephyr. It writes 1234 to register 5 and reads three registers from there. Its program does not end by itself; press Ctrl-C:

```sh
cmake -G Ninja -S examples/tcp_client/zephyr -B build-zephyr-client \
      -DBOARD=native_sim/native/64 -DZEPHYR_EXTRA_MODULES="$PWD" \
      -DCONFIG_EXAMPLE_PORT=1502 -DCONFIG_EXAMPLE_REGISTER=5 \
      -DCONFIG_EXAMPLE_VALUE=1234 -DCONFIG_EXAMPLE_QUANTITY=3
cmake --build build-zephyr-client
build-zephyr-client/zephyr/zephyr.exe
```

In the simulator, the examples use the network of the computer, so `127.0.0.1` is this computer.

For a board with Ethernet, give its name as `BOARD`. In `prj.conf`, change the address of the board, `CONFIG_NET_CONFIG_MY_IPV4_ADDR`. The client also needs the address of the server, `CONFIG_EXAMPLE_ADDRESS`. The files `Kconfig` in both folders describe all settings. The server listens only on the address of the board. **Everyone who reaches it can change the values.**

### Settings for your own program

Zephyr's defaults are too small for a server with several clients. For `n` clients at the same time:

| Setting | At least | If it is too small |
|---|---|---|
| `CONFIG_ZVFS_POLL_MAX` | `n` + 1; for a client 2 | `omnimodbus_server_open()` returns `OMNIMODBUS_ERROR_SYSTEM` with `ENOMEM`. Below 2, `CONFIG_OMNIMODBUS_TCP` is not available |
| `CONFIG_NET_MAX_CONTEXTS`, `CONFIG_NET_MAX_CONN` | `n` + 2 | A new client gets no connection. One is for listening and one for a client that the server refuses. Add some, because a closed connection keeps its place for a short time (`CONFIG_NET_TCP_TIME_WAIT_DELAY`) |

If other parts of the program use sockets, add theirs, too. With your own event loop, `CONFIG_ZVFS_POLL_MAX` counts all entries of one `zsock_poll()` call, and an entry that waits for sending and receiving counts twice.

- **Host names** need `CONFIG_DNS_RESOLVER` and the address of a name server. The lookup in `omnimodbus_tcp_client()` ends after about 5 s. Without the resolver, or with offloaded sockets such as those of the simulator, use addresses in numbers. If several threads look up names at the same time, raise `CONFIG_DNS_NUM_CONCUR_QUERIES`: with the default of 1, the second one gets `OMNIMODBUS_ERROR_SYSTEM` with `EAGAIN`.
- **Address with an interface**, such as `fe80::1%1`: the part after `%` is the number or the exact name of the interface.
- **Lost peers:** `CONFIG_NET_TCP_KEEPALIVE=y` lets the network find a peer that has gone without a word. The library then switches this on for each connection.

### Short waits on Zephyr

When Zephyr's own network has no free buffer, it waits for one, also inside a library function that otherwise never waits, such as `omnimodbus_server_step()`. This can happen when a connection is opened or closed, sends or receives. Each wait takes about `CONFIG_NET_TCP_PKT_ALLOC_TIMEOUT`: 100 ms by default, and 10 ms at the shortest. In one step, the waits of all connections add up, so a server with many clients can need much longer. Set the option to 10, as the examples do, and give the network enough buffers (`CONFIG_NET_BUF_TX_COUNT`, `CONFIG_NET_PKT_TX_COUNT`).

If a send gets no buffer in that time, the library tries again until the time limit of the request or reply. A connection that cannot be opened for this reason fails with `OMNIMODBUS_ERROR_SYSTEM` and `ENOBUFS`.

## TCP client

```c
#include <omnimodbus/client.h>
#include <omnimodbus/tcp.h>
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

Set both structures up once, and make as many calls as you like before the close. [`examples/tcp_client`](examples/tcp_client) is a whole program with a command line.

- **Unit:** `OMNIMODBUS_UNIT_TCP` for a device that is connected directly by TCP. Behind a gateway, use the unit of the device.
- **Time limits:** by default, 5 s to connect and 1 s for the reply. `struct omnimodbus_client_settings` has all of them.
- **An error does not tell whether a write was carried out**, because the reply may have been lost. Only after `OMNIMODBUS_ERROR_ARGUMENT`, `OMNIMODBUS_ERROR_BUSY` and an exception was it not. Two exceptions are different: after 5 the server is still working on it, and after 0x0B a gateway got no reply from the device. So the client repeats no request unless you set `retries`.
- **After a time-out**, go on with the next call. The client drops the late reply.
- **After `OMNIMODBUS_ERROR_CLOSED`**, close the client and open it again. Or set `reconnect`; then each request that finds the connection closed tries once to connect again.
- **Other function codes:** `omnimodbus_raw_request()` sends any request PDU.

**Your own event loop.** `omnimodbus_client_step()` never waits ([except for a short time on Zephyr](#short-waits-on-zephyr)), so one thread can run many clients:

```c
#include <omnimodbus/client.h>
#include <omnimodbus/tcp.h>

/* Runs one request. Add the descriptors of your program to entries. */
enum omnimodbus_result run(struct omnimodbus_client *client, struct omnimodbus_tcp *tcp,
		    const struct omnimodbus_request *request)
{
	enum omnimodbus_result result = omnimodbus_client_start(client, request);

	if (result != OMNIMODBUS_OK) {
		return result;
	}
	while ((result = omnimodbus_client_step(client)) == OMNIMODBUS_PENDING) {
		omnimodbus_pollfd entries[1];
		size_t count = omnimodbus_tcp_poll_entries(tcp, entries, 1);
		uint64_t now = tcp->transport.ops->now_us(tcp->transport.context);
		uint64_t deadline = omnimodbus_client_deadline(client);
		int timeout = -1; /* no limit */

		if (deadline != OMNIMODBUS_NEVER) {
			timeout = deadline > now ? (int)((deadline - now) / 1000 + 1) : 0;
		}
		poll(entries, count, timeout);
	}
	return result;
}
```

## Serial master

A master is the same client on another transport. All calls, the settings and the notes above hold, apart from what this section says:

```c
#include <omnimodbus/client.h>
#include <omnimodbus/serial_linux.h>
#include <stdio.h>

int main(void)
{
	const struct omnimodbus_serial_settings line = {.baud = 9600, .parity = OMNIMODBUS_PARITY_EVEN};
	struct omnimodbus_serial serial;
	struct omnimodbus_client client = {0};
	uint16_t values[2];
	enum omnimodbus_result result = omnimodbus_serial_linux(&serial, "/dev/ttyUSB0", &line);

	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_client_open(&client, &serial.transport, NULL);
	}
	if (result == OMNIMODBUS_OK) {
		/* Unit 17, two registers from address 100. */
		result = omnimodbus_read_holding_registers(&client, 17, 100, 2, values);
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

[`examples/rtu_master`](examples/rtu_master) is a whole program with a command line.

- **Line settings:** all devices on a line need the same. The defaults are those of the specification: 19200 baud, even parity, 1 stop bit. If the driver cannot do what you set, the first request returns `OMNIMODBUS_ERROR_NOT_SUPPORTED`.
- **RS-485:** most USB adapters switch between sending and receiving by themselves; keep the default mode for them. For a port whose driver switches with RTS, set `mode` to `OMNIMODBUS_SERIAL_RS485`.
- **Unit:** 1 to 247. A write to unit 0, `OMNIMODBUS_RTU_BROADCAST`, goes to all slaves. None of them replies, so `OMNIMODBUS_OK` then says only that it was sent.
- **Time for the reply:** set `reply_ms` longer than the slowest device needs. RTU has no transaction identifier, so a reply that comes later can pass for the reply to the next request. It must also be longer than both RTS delays together.
- **After a damaged reply**, the call returns at once, but the next request goes out only when the time for the reply is over. Until then, the right reply could still come. Keep the client open: closing it forgets this wait.
- **Echo:** some RS-485 circuits return the sent bytes. Set `local_echo` for them. Without it, the echo of code 5 or 6 can pass for the reply, although no device may have carried out the write.
- **USB adapters** can hold bytes back for up to 16 ms, so a pause of up to 20 ms inside a reply is accepted. `piece_gap_ms` changes this.
- **Lines without real timing,** such as pseudo terminals: a reply that comes before the request could have left at the set baud rate is dropped. If a simulated slave answers too fast, set a high baud rate, or use `tests/pty_pair.c`, which delays the bytes as a real line does.
- **One master:** the library does not notice another program on the same port.

For your own event loop, use `omnimodbus_serial_poll_entries()` with a `struct pollfd` in place of `omnimodbus_tcp_poll_entries()`.

## TCP server

```c
#include <omnimodbus/server.h>
#include <omnimodbus/tcp.h>
#include <stdio.h>
#include <string.h>

static uint16_t registers[100];
/* The array, the address of its first register, the number of registers. */
static struct omnimodbus_tables tables = {.holding_registers = {registers, 0, 100}};
static struct omnimodbus_server_connection connections[4]; /* one for each client */
static struct omnimodbus_tcp_slot slots[5];                /* one more than connections */

int main(void)
{
	const struct omnimodbus_server_settings settings = {
		.callbacks = &omnimodbus_table_callbacks,
		.context = &tables,
		.connections = connections,
		.connection_count = 4,
	};
	struct omnimodbus_tcp tcp;
	struct omnimodbus_server server = {0};
	enum omnimodbus_result result = omnimodbus_tcp_server(&tcp, "127.0.0.1", OMNIMODBUS_TCP_PORT, slots, 5);

	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_server_open(&server, &tcp.transport, &settings);
	}
	while (result == OMNIMODBUS_OK) {
		/* Your own work, at least once a second. */
		result = omnimodbus_server_run(&server, 1000);
	}
	fprintf(stderr, "%s\n", omnimodbus_result_text(result));
	if (result == OMNIMODBUS_ERROR_SYSTEM) {
		/* For example that the port needs a special right. */
		fprintf(stderr, "%s\n", strerror(tcp.transport.system_error));
	}
	omnimodbus_server_close(&server);
	return 1;
}
```

[`examples/tcp_server`](examples/tcp_server) is a whole program with all four tables and a command line.

- **Address:** the server listens only on the address that you write out, in numbers. `"127.0.0.1"` is for clients on the same computer, `"0.0.0.0"` for all IPv4 networks of the computer. An IPv6 server, for example on `"::"`, takes no IPv4 clients; open two servers for both.
- **Port:** on many systems, a port below 1024 needs a special right, and 502 is one. With port 0 the system chooses, and `omnimodbus_tcp_port()` tells the port.
- **Which clients may connect:** set `accept` in the settings. It sees the address of a new client before anything is read from it. This is no login: whoever has an allowed address gets in.
- **More clients than connections:** a new client gets the place of the one that has had no request for the longest time, if that was at least 60 s. Otherwise it is refused.
- **Time limits:** a client loses its connection when a request does not end 5 s after its first byte, or when a reply cannot be sent within 5 s. The system also takes replies for a client that never reads, often some megabytes. Until these buffers are full, the server cannot notice it, and the client counts as one without requests. A client without requests stays connected, unless you set `idle_ms` or a new client needs its place. `struct omnimodbus_server_settings` has all limits.
- **Failures:** a fault of one client closes only its connection. If `omnimodbus_server_run()` returns anything but `OMNIMODBUS_OK`, no new client can come any more: close the server and open it again.
- **Unit:** the ready-made tables answer every unit.

**Your own data functions.** Set `callbacks` to your own `struct omnimodbus_server_callbacks`; [the rules for callbacks](#callbacks) apply. They run in the thread that calls the server, and all clients wait while one runs.

**Your own event loop.** `omnimodbus_server_step()` never waits ([except for a short time on Zephyr](#short-waits-on-zephyr)). Use it with `omnimodbus_tcp_poll_entries()` and `omnimodbus_server_deadline()`, like the client above. The array for `poll()` then needs one entry for each slot. The deadline is often `OMNIMODBUS_NEVER`, when only a client can give the server something to do. A step of the server never returns `OMNIMODBUS_PENDING`: step again after each `poll()`.

## Serial slave

A slave is the same server on another transport. The tables, your own data functions and `begin` and `end` work as on TCP:

```c
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/server.h>
#include <stdio.h>
#include <string.h>

static uint16_t registers[100];
static struct omnimodbus_tables tables = {.holding_registers = {registers, 0, 100}};
static struct omnimodbus_server_connection connection; /* one, because there is one line */

int main(void)
{
	const struct omnimodbus_serial_settings line = {.baud = 9600, .parity = OMNIMODBUS_PARITY_EVEN};
	const struct omnimodbus_server_settings settings = {
		.callbacks = &omnimodbus_table_callbacks,
		.context = &tables,
		.connections = &connection,
		.connection_count = 1,
		.unit = 17,
	};
	struct omnimodbus_serial serial;
	struct omnimodbus_server server = {0};
	enum omnimodbus_result result = omnimodbus_serial_linux(&serial, "/dev/ttyUSB0", &line);

	if (result == OMNIMODBUS_OK) {
		result = omnimodbus_server_open(&server, &serial.transport, &settings);
	}
	while (result == OMNIMODBUS_OK) {
		/* Your own work, for much less than half a second. */
		result = omnimodbus_server_run(&server, 1000);
	}
	fprintf(stderr, "%s\n", omnimodbus_result_text(result));
	if (result == OMNIMODBUS_ERROR_SYSTEM) {
		/* For example that there is no such port. */
		fprintf(stderr, "%s\n", strerror(serial.transport.system_error));
	}
	omnimodbus_server_close(&server);
	return 1;
}
```

[`examples/rtu_slave`](examples/rtu_slave) is a whole program with all four tables and a command line. The line settings, RS-485 and USB adapters are as for the [serial master](#serial-master).

- **Unit:** needed, 1 to 247, and different for each slave on the line. The slave ignores requests to other units. It carries out writes to unit 0, the broadcast, and never replies to them. Your data functions see which unit a request has.
- **Old requests are dropped.** A reply that comes too late would disturb the other units. So a reply begins at most 500 ms after the request, or not at all; `request_age_ms` changes this. Linux does not tell when a byte came in, so the slave counts from its last look at the line, and looks at least every 250 ms. If your program or a data function takes longer than about 200 ms, the slave can drop a request that is still in time. It does not look while it replies, so with long replies at 4800 baud or below, a program that is busy when the reply ends can also lose the next request; a longer `request_age_ms` prevents this. **A write whose data function took too long is carried out without a reply.**
- **Damaged bytes** are dropped, together with everything up to the next pause of 20 ms. The slave also waits for such a pause after it opens the port.
- **Echo:** set `local_echo` if the line returns the sent bytes. Without it, the slave takes its own reply to code 5, 6 or 22 for a new request, and writes again for ever.
- **Failures:** `omnimodbus_server_open()` reports a port that does not open. If the port fails later, for example because the adapter was pulled out, or if a reply has not left within 5 s, `omnimodbus_server_run()` returns an error. The latter also happens if your program does not call it for 5 s after a reply has begun. Then close the server and open it again.

For your own event loop, use `omnimodbus_serial_poll_entries()`, and always step at the deadline: here it is never `OMNIMODBUS_NEVER`.

## TCP client with your own connection

If you do not use `client.h`, build the PDU behind the space for the header, then finish the frame in place:

```c
#include <omnimodbus/tcp_frame.h>

/* Returns the number of bytes to send. */
size_t make_request(uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX], uint16_t transaction, size_t *pdu_length)
{
	*pdu_length = omnimodbus_request_read(&frame[OMNIMODBUS_TCP_HEADER_LENGTH], OMNIMODBUS_PDU_MAX,
				       OMNIMODBUS_READ_HOLDING_REGISTERS, 100, 2);

	return omnimodbus_tcp_frame_finish(frame, OMNIMODBUS_TCP_FRAME_MAX, transaction, 1, *pdu_length);
}
```

Give the received bytes to the decoder. Use one decoder for each connection, set to zero when the connection opens:

```c
/* Returns true when the reply to this request has arrived; *result then says what it was. */
bool take_bytes(struct omnimodbus_tcp_decoder *decoder, const uint8_t *data, size_t length,
		const uint8_t *request, size_t request_length, uint16_t transaction,
		uint16_t registers[2], enum omnimodbus_result *result)
{
	while (length > 0) {
		struct omnimodbus_tcp_frame reply;
		const uint8_t *values;

		*result = omnimodbus_tcp_decode(decoder, &data, &length, &reply);
		if (*result != OMNIMODBUS_OK) {
			return true; /* Close the connection. */
		}
		if (reply.pdu == NULL || !omnimodbus_tcp_reply_matches(&reply, transaction)) {
			continue; /* Not complete yet, or the late reply to an earlier request. */
		}
		*result = omnimodbus_reply_check(request, request_length, reply.pdu, reply.pdu_length,
					  &values);
		if (*result == OMNIMODBUS_OK) {
			omnimodbus_get_registers(registers, values, 2);
		}
		return true;
	}
	return false;
}
```

Take a new transaction identifier for each request on a connection, also when you repeat one. This example has one open request at a time. With more open requests, keep the bytes that are left after a reply and decode them too.

`request` is the request PDU, so `&frame[OMNIMODBUS_TCP_HEADER_LENGTH]` from above.

A result from 1 to 0x0B is the exception code that the server sent. The errors that the library itself finds start at 0x100. `omnimodbus_result_text()` gives a text for each result.

## Numbers of more than one register

Modbus has only registers of 16 bits. A device that sends a larger number chooses the order of its bytes, and its manual names that order. For a `float` that starts with the low register:

```c
#include <omnimodbus/convert.h>

float temperature(const uint16_t registers[2])
{
	return omnimodbus_get_float(registers, OMNIMODBUS_ORDER_CDAB);
}
```

## Server with your own connection

If you do not use `server.h`, `omnimodbus_server_reply()` checks a request PDU, calls your callbacks for the data and writes the reply PDU:

```c
#include <omnimodbus/tcp_frame.h>

extern const struct omnimodbus_server_callbacks callbacks;

/* Answers one received frame. Returns the number of bytes to send, or 0 for no reply. */
size_t answer(const struct omnimodbus_tcp_frame *request, void *context,
	      const struct omnimodbus_address *peer, uint8_t frame[OMNIMODBUS_TCP_FRAME_MAX])
{
	const struct omnimodbus_access access = {
		.context = context, .unit = request->unit, .peer = peer};
	size_t length = omnimodbus_server_reply(&callbacks, &access, request->pdu, request->pdu_length,
					 &frame[OMNIMODBUS_TCP_HEADER_LENGTH], OMNIMODBUS_PDU_MAX);

	return omnimodbus_tcp_frame_finish(frame, OMNIMODBUS_TCP_FRAME_MAX, request->transaction,
				    request->unit, length);
}
```

- `omnimodbus_tcp_decoder_missing()` says how many bytes the decoder still needs. If you never ask the socket for more, the next request waits in the system and you need no buffer for it.
- Limit the time from the first byte of a TCP frame to its last, and then close the connection. The decoder does not know the time, so a client that stops inside a frame would hold its connection for ever. A client needs the same limit for replies.

### Callbacks

These rules hold for `omnimodbus_server_reply()` and for `server.h`:

- Each callback gets the `struct omnimodbus_access` of the request: your own `context`, the unit, and the address of the client. The library passes it on and does not use it, so `peer` may be `NULL`.
- A function code whose callback is `NULL` is answered with exception 1. Codes 22 and 23 need both `read_registers` and `write_registers`. A server that sets a callback but does not offer all of its codes checks the function code before the call.
- A callback gets only a valid quantity and an address range inside 0 to 65535. It refuses the addresses that its own tables do not have.
- One request is one call for the whole block, also when it writes 123 registers. Codes 22 and 23 are the exception: code 22 makes a read and a write call, and code 23 a read, a write and a second read call.
- **A write callback that refuses must not have stored any part of the write**, because the client reads an exception as "nothing changed". The first read of code 23 only shows that the read is allowed, before anything is written. If the second one is refused all the same, the write stays.

## Serial master with your own port

If you do not use `client.h`, build the PDU at offset `OMNIMODBUS_RTU_HEADER_LENGTH` and call `omnimodbus_rtu_frame_finish()`, which adds the unit and the checksum. Its argument `unit_max` is the highest unit that you allow: `OMNIMODBUS_RTU_UNIT_MAX`, unless a device uses the reserved units 248 to 255. While you receive, `omnimodbus_rtu_reply_missing()` says how many bytes the reply still needs. Receive no more than that. When it returns 0, the reply has ended; if the line pauses earlier, the reply is damaged. For `OMNIMODBUS_RTU_LENGTH_UNKNOWN`, only a pause ends the reply. Then call `omnimodbus_rtu_reply_check()`, and give the PDU that it returns to `omnimodbus_reply_check()`.

- Discard received bytes before you send, and any echo of your own bytes.
- After `OMNIMODBUS_ERROR_UNIT_MISMATCH`, go on waiting until your timeout ends.
- After `OMNIMODBUS_ERROR_FRAME_TOO_LONG`, `OMNIMODBUS_ERROR_MALFORMED` or `OMNIMODBUS_ERROR_CHECKSUM` from `omnimodbus_rtu_reply_check()`, and after `OMNIMODBUS_ERROR_FUNCTION_MISMATCH` or `OMNIMODBUS_ERROR_MALFORMED` from `omnimodbus_reply_check()`, send nothing until your timeout ends. The reply may still come, and it would pass for the reply to a new request.
- Do not wait for a reply to a broadcast (unit 0).

## Serial slave with your own port

Collect the received bytes in a buffer of at least 264 bytes: the longest frame, 256, and a short request behind it. `omnimodbus_rtu_next_request()` finds the request for your unit in them:

```c
#include <omnimodbus/rtu_frame.h>

/* Looks for a request in the buffer and answers it. Returns the number of bytes to remove from the
 * front. *reply_length is the number of bytes to send; 0 for no reply. */
size_t take_request(const struct omnimodbus_server_callbacks *callbacks, void *context, uint8_t unit,
		    const uint8_t *data, size_t length, enum omnimodbus_rtu_line line,
		    uint8_t reply[OMNIMODBUS_RTU_FRAME_MAX], size_t *reply_length,
		    enum omnimodbus_result *result)
{
	struct omnimodbus_access access = {.context = context};
	struct omnimodbus_rtu_request request;
	size_t used;

	*reply_length = 0;
	*result = omnimodbus_rtu_next_request(data, length, line, unit, &used, &request);
	if (*result != OMNIMODBUS_OK) {
		return used;
	}
	access.unit = request.unit;
	*reply_length = omnimodbus_server_reply(callbacks, &access, request.pdu, request.pdu_length,
					 &reply[OMNIMODBUS_RTU_HEADER_LENGTH], OMNIMODBUS_PDU_MAX);
	if (request.unit == OMNIMODBUS_RTU_BROADCAST) {
		*reply_length = 0; /* Every slave carries it out, and nobody replies. */
	} else {
		*reply_length = omnimodbus_rtu_frame_finish(reply, OMNIMODBUS_RTU_FRAME_MAX, unit,
						     OMNIMODBUS_RTU_UNIT_MAX, *reply_length);
	}
	return used;
}
```

- Call it after each read with `OMNIMODBUS_RTU_ACTIVE`, and again when the line has been silent: with `OMNIMODBUS_RTU_SILENT` after 3.5 characters, and with `OMNIMODBUS_RTU_PAUSED` after a time that is also longer than your system can delay a part of a frame, about 20 ms for a USB adapter. A request is carried out only when the line is silent behind it.
- **Never pass `OMNIMODBUS_RTU_PAUSED` too early.** Data inside a frame can look like a write, and this time keeps the slave from carrying it out. If your system adds no delay, both times are the same: pass only `OMNIMODBUS_RTU_PAUSED`.
- **After a result other than `OMNIMODBUS_OK` and `OMNIMODBUS_PENDING`, drop everything that arrives before the next pause**, because nobody knows where the next frame starts. If the line was already `OMNIMODBUS_RTU_PAUSED`, drop nothing: the next byte starts a new frame.
- Call it within the time that the master waits after a broadcast, usually 100 ms. A broadcast with other bytes behind it is dropped, and the master does not notice.
- Discard the echo of your own bytes. The reply to code 6 equals its request, so a slave that reads its echo writes again.
- A function code that is not public has no known length. Its frame ends only at a pause, and a request right behind it is lost. This also holds for 43/13 and for code 8 with sub-function 0.

## Threads

The library has no global or static variables that change. You can use any number of clients, servers and connections at the same time, in any threads, without a lock, as long as each call has its own buffers and decoder. One `struct omnimodbus_client` or `struct omnimodbus_server`, with its `struct omnimodbus_tcp` or `struct omnimodbus_serial`, belongs to one thread at a time.

The library takes no lock, so your code protects what threads share:

- **A decoder or buffer** used by several threads needs a lock.
- **The data behind the callbacks**, also the arrays of the ready-made tables, needs a lock when anything else uses it. Hold it during a whole request, not in each callback, because codes 22 and 23 read and write in several callbacks. With `server.h`, take it in `begin` and release it in `end`, both in the settings. Otherwise hold it during the whole `omnimodbus_server_reply()` call. A request never waits, unless your callbacks do.

## Tests

The tests run on the host and need only CMake 3.20 or later and GCC or Clang:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

With a C++ compiler, they also check that every header works in C++. To find memory errors and undefined behaviour, build them with sanitizers. If AddressSanitizer does not work on your host, use `undefined` alone:

```sh
cmake -S . -B build-sanitizers -DOMNIMODBUS_SANITIZERS=address,undefined
cmake --build build-sanitizers
ctest --test-dir build-sanitizers --output-on-failure
```

If CMake finds libmodbus, the tests also run the TCP client, the TCP server, the serial master and the serial slave against it; for a copy in an unusual place, add `-DCMAKE_PREFIX_PATH=<its folder>`. The tests use the network only on `127.0.0.1` and `::1`, and pseudo terminals in place of serial ports.

The programs `omnimodbus_fuzz_*` are fuzz targets. The normal test run gives each a fixed row of random inputs. For real fuzzing, build them with libFuzzer, which needs Clang on Linux, and start one:

```sh
cmake -S . -B build-fuzz -DCMAKE_C_COMPILER=clang -DOMNIMODBUS_LIBFUZZER=ON \
      -DOMNIMODBUS_SANITIZERS=address,undefined
cmake --build build-fuzz
build-fuzz/tests/omnimodbus_fuzz_tcp_client -max_total_time=60
```

The names of the tests start with `omnimodbus.`.

**Zephyr.** On Linux, in a Zephyr environment, this builds and runs the tests and the examples for Zephyr:

```sh
sh scripts/test-zephyr.sh
```

It tests TCP on Zephyr's own network, in the simulator and on an emulated Arm Cortex-M3. It also runs the examples for Zephyr and Linux against each other on `127.0.0.1`. The tests and examples also have the files that twister, Zephyr's test runner, needs.

## Licence

Apache-2.0, see [LICENSE](LICENSE).
