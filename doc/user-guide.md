# User guide of OmniModbus

For a developer who writes a Modbus client, server, master or slave with this library. The chapters on the server, the master and the slave start with a complete, short program; the one of the client is in the README. These programs were compiled on Linux, but not run as printed; the programs in `examples/` are run by the tests. What you must know for real use follows. If you have not run the library yet, begin with [Getting started](getting-started.md). The [API reference](api.md) lists all calls, and the headers hold the full contract of each.

- [Add it to a build](#add-it-to-a-build)
- [TCP client](#tcp-client), [TCP server](#tcp-server)
- [Serial master](#serial-master), [Serial slave](#serial-slave): RTU
- [Serial line on Zephyr](#serial-line-on-zephyr)
- [When a call can wait](#when-a-call-can-wait), [Your own event loop](#your-own-event-loop)
- [Your own data functions](#your-own-data-functions), [Threads](#threads)
- [Numbers of more than one register](#numbers-of-more-than-one-register)
- [Settings for Zephyr](#settings-for-zephyr)
- [Your own connection](#your-own-connection): only the messages and frames, without `client.h` and `server.h`

Two words are used throughout. A *unit* is the address of a device, also called slave ID. A *PDU* (protocol data unit) is the part of a message that is the same on TCP and on a serial line.

**Modbus has no login and no encryption.** Everyone who reaches a server or a serial line can read and change the data. Use it only on a protected network, never directly on the internet. [SECURITY.md](../SECURITY.md) has more.

## Add it to a build

**CMake, without Zephyr.** Add the folder and link the target. Your program can then use `#include <omnimodbus.h>`, which brings in every header that your system has:

```cmake
add_subdirectory(omnimodbus)
target_link_libraries(my_program PRIVATE omnimodbus::omnimodbus)
```

**Zephyr.** Add the folder as a module with `-DZEPHYR_EXTRA_MODULES=<absolute path>`, or in the west manifest (not tried). Set `CONFIG_OMNIMODBUS=y`, and see [Settings for Zephyr](#settings-for-zephyr). For a first `prj.conf`, copy the one of the example for your role: [`tcp_client`](../examples/tcp_client/zephyr), [`tcp_server`](../examples/tcp_server/zephyr), [`rtu_master`](../examples/rtu_master/zephyr) or [`rtu_slave`](../examples/rtu_slave/zephyr). **TCP needs Zephyr 4.4 or later**; an older version gives an error in the build, unless you leave TCP out with `CONFIG_OMNIMODBUS_TCP=n`. The library does not use Zephyr's own Modbus stack (`CONFIG_MODBUS`); the two have different names, so that one image can hold both.

**Leave parts out.** The messages and frames are always there. All other parts are there too, unless you switch them off. If your program uses a part that a CMake build left out, it fails to link:

| Part | CMake | Zephyr |
|---|---|---|
| Client, also the serial master | `-DOMNIMODBUS_CLIENT=OFF` | `CONFIG_OMNIMODBUS_CLIENT=n` |
| Server, also the serial slave | `-DOMNIMODBUS_SERVER=OFF` | `CONFIG_OMNIMODBUS_SERVER=n` |
| TCP connections | `-DOMNIMODBUS_TCP=OFF` | `CONFIG_OMNIMODBUS_TCP=n`; it also needs `CONFIG_NET_SOCKETS` |
| Serial line | `-DOMNIMODBUS_SERIAL=OFF` | `CONFIG_OMNIMODBUS_SERIAL=n`; it also needs `CONFIG_UART_INTERRUPT_DRIVEN` |

The tests and examples for Linux need all parts.

## TCP client

The [first program](../README.md#your-first-program) of the README is a whole client. It has three steps: `omnimodbus_tcp_client()` stores the address, `omnimodbus_client_open()` starts to connect, and then there is one call for each request. The first request waits for the connection and reports if it fails.

Set both structures up once, and make as many calls as you like before the close. [`examples/tcp_client`](../examples/tcp_client) is a whole program with a command line.

- **Address:** a host name or an address in numbers. Only a name needs a lookup, and [the lookup waits](#when-a-call-can-wait).
- **Unit:** `OMNIMODBUS_UNIT_TCP` for a device that is connected directly by TCP. Behind a gateway, use the unit of the device.
- **Time limits:** by default, 5 s to connect and 1 s for the reply. `struct omnimodbus_client_settings` has all of them.
- **An error does not tell whether a write was carried out**, because the reply may have been lost. Only after `OMNIMODBUS_ERROR_ARGUMENT`, `OMNIMODBUS_ERROR_BUSY` and an exception was it not. Two exceptions are different: after 5 the server is still working on it, and after 0x0B a gateway got no reply from the device. So the client repeats no request unless you set `retries`.
- **After a time-out**, go on with the next call. The client drops the late reply.
- **After `OMNIMODBUS_ERROR_CLOSED`**, close the client and open it again. Or set `reconnect`; then each request that finds the connection closed tries once to connect again.
- **After `OMNIMODBUS_ERROR_SYSTEM`**, `tcp.transport.system_error` has the `errno` value.
- **Other function codes:** `omnimodbus_raw_request()` sends any request PDU. The library checks only the function code of the reply; you check the data.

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

[`examples/tcp_server`](../examples/tcp_server) is a whole program with all four tables and a command line.

- **Address:** the server listens only on the address that you write out, in numbers. `"127.0.0.1"` is for clients on the same computer, `"0.0.0.0"` for all IPv4 networks of the computer. An IPv6 server, for example on `"::"`, takes no IPv4 clients; open two servers for both.
- **Port:** on many systems, a port below 1024 needs a special right, and 502 is one. With port 0 the system chooses, and `omnimodbus_tcp_port()` tells the port.
- **Which clients may connect:** set `accept` in the settings. It sees the address of a new client before anything is read from it. This is no login: whoever has an allowed address gets in.
- **More clients than connections:** a new client gets the place of the one that has had no request for the longest time, if that was at least 60 s. Otherwise it is refused.
- **Time limits:** a client loses its connection when a request does not end 5 s after its first byte, or when a reply cannot be sent within 5 s. The system also takes replies for a client that never reads, often some megabytes. Until these buffers are full, the server cannot notice it, and the client counts as one without requests. A client without requests stays connected, unless you set `idle_ms` or a new client needs its place. `struct omnimodbus_server_settings` has all limits.
- **Failures:** a fault of one client closes only its connection. If `omnimodbus_server_run()` returns anything but `OMNIMODBUS_OK`, no new client can come any more: close the server and open it again.
- **Unit:** the ready-made tables answer every unit.

## Serial master

A master is the same client on another transport. All calls, the settings and the notes of the [TCP client](#tcp-client) hold, apart from what this chapter says. The program is for Linux; [on Zephyr](#serial-line-on-zephyr), only the way to name the port differs:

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

[`examples/rtu_master`](../examples/rtu_master) is a whole program with a command line.

- **Line settings:** all devices on a line need the same. The defaults are those of the specification: 19200 baud, even parity, 1 stop bit. If the driver cannot do what you set, the first request returns `OMNIMODBUS_ERROR_NOT_SUPPORTED`.
- **RS-485:** most USB adapters switch between sending and receiving by themselves; keep the default mode for them. For a port whose driver switches with RTS, set `mode` to `OMNIMODBUS_SERIAL_RS485`. If the first request then returns `OMNIMODBUS_ERROR_NOT_SUPPORTED`, the driver cannot do it, and [the library can](#rs-485-without-the-help-of-the-driver).
- **Unit:** 1 to 247. A write to unit 0, `OMNIMODBUS_RTU_BROADCAST`, goes to all slaves. None of them replies, so `OMNIMODBUS_OK` then says only that it was sent. The specification reserves the units 248 to 255; if a device uses one all the same, set `unit_max` to 255 in the settings of the client.
- **Time for the reply:** set `reply_ms` longer than the slowest device needs. RTU has no transaction identifier, so a reply that comes later can pass for the reply to the next request. It must also be longer than both RTS delays together.
- **After a damaged reply**, the call returns at once, but the next request goes out only when the time for the reply is over. Until then, the right reply could still come. Keep the client open: closing it forgets this wait.
- **Echo:** some RS-485 circuits return the sent bytes. Set `local_echo` for them. Without it, the echo of code 5 or 6 can pass for the reply, although no device may have carried out the write.
- **USB adapters** can hold bytes back for up to 16 ms, so a pause of up to 20 ms inside a reply is accepted. `piece_gap_ms` changes this.
- **Lines without real timing,** such as pseudo terminals: a reply that comes before the request could have left at the set baud rate is dropped. If a simulated slave answers too fast, set a high baud rate, or use [`tests/pty_pair.c`](../tests/pty_pair.c), which delays the bytes as a real line does.
- **One master:** the library does not notice another program on the same port.

### RS-485 without the help of the driver

This is for Linux, for master and slave. With `OMNIMODBUS_SERIAL_RTS`, the library itself makes RTS high before it sends, and low when the last bit has left. Use it only if `OMNIMODBUS_SERIAL_RS485` does not work. It is not yet tested with a real transceiver.

```c
#include <omnimodbus/serial_linux.h>

const struct omnimodbus_serial_settings line = {
	.baud = 9600,
	.mode = OMNIMODBUS_SERIAL_RTS,
	.rts_after_ms = 1,
};
```

- **It is less exact.** The line is released up to about 2 ms after the last bit, or later on a busy computer. The start of a reply that comes earlier is lost. If requests time out, check first whether the device can wait longer before it replies.
- **Level:** if your circuit sends while RTS is low, set `rts_on_send` to `OMNIMODBUS_RTS_LOW`.
- **Delays:** `rts_before_ms` gives the transceiver time to switch on. Set `rts_after_ms` if the last characters of your frames are cut off: some drivers, often those of USB adapters, cannot tell when the last bit has left.
- **Step on time.** With your own event loop, step at the deadline: until then, the port holds the line, and no other device can send. The blocking calls do this by themselves.
- **When it cannot release the line:** if the program is killed while it sends, the line can stay taken until the port is opened again. With RTS high while sending, the system usually makes RTS low by itself.
- **Another pin than RTS:** set `set_direction` to your own function, for example for a GPIO. The library calls it with `true` before it sends and with `false` after that, and when the port opens. It returns 0, or an `errno` value, and must not wait. If it cannot switch to receiving, also when the port closes, your program must release the line itself.
- **Closing while the port sends** releases the line at once and cuts the frame off.
- **`OMNIMODBUS_ERROR_NOT_SUPPORTED`** means that the port has no RTS that a program can switch, or that the driver switches already, for example because the devicetree says so. Then use `OMNIMODBUS_SERIAL_RS485`.

## Serial slave

A slave is the same server on another transport. The tables, your own data functions and `begin` and `end` work as on TCP. The program is for Linux:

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

[`examples/rtu_slave`](../examples/rtu_slave) is a whole program with all four tables and a command line. The line settings, RS-485 and USB adapters are as for the [serial master](#serial-master).

- **Unit:** needed, 1 to 247, and different for each slave on the line. For one of the reserved units 248 to 255, set `unit_max` to 255 too. The slave ignores requests to other units. It carries out writes to unit 0, the broadcast, and never replies to them. Your data functions see which unit a request has.
- **Old requests are dropped.** A reply that comes too late would disturb the other units. So a reply begins at most 500 ms after the request, or not at all; `request_age_ms` changes this. With RS-485, the delay before the first bit comes on top. Linux does not tell when a byte came in, so the slave counts from its last look at the line, and looks at least every 250 ms. If your program or a data function takes longer than about 200 ms, the slave can drop a request that is still in time. It does not look while it replies, so with long replies at 4800 baud or below, a program that is busy when the reply ends can also lose the next request; a longer `request_age_ms` prevents this. **A write whose data function took too long is carried out without a reply.**
- **Damaged bytes** are dropped, together with everything up to the next pause of 20 ms. The slave also waits for such a pause after it opens the port.
- **Echo:** set `local_echo` if the line returns the sent bytes. Without it, the slave takes its own reply to code 5, 6 or 22 for a new request, and writes again for ever.
- **Failures:** `omnimodbus_server_open()` reports a port that does not open. If the port fails later, for example because the adapter was pulled out, or if a reply has not left within 5 s, `omnimodbus_server_run()` returns an error. The latter also happens if your program does not call it for 5 s after a reply has begun. Then close the server and open it again.

## Serial line on Zephyr

Everything in the two chapters above holds, but the port has another header, and the library switches an RS-485 transceiver with two pins. The line comes from the devicetree, for example in an overlay:

```dts
&uart1 {
	status = "okay";
	current-speed = <9600>;
};

/ {
	zephyr,user {
		driver-enable-gpios = <&gpio0 1 GPIO_ACTIVE_HIGH>;
		receiver-enable-gpios = <&gpio0 2 GPIO_ACTIVE_LOW>;
	};
};
```

This function takes the place of `omnimodbus_serial_linux()`; the calls that follow are the same:

```c
#include <omnimodbus/serial_zephyr.h>

enum omnimodbus_result prepare(struct omnimodbus_serial *serial)
{
	static const struct omnimodbus_serial_settings line = {
		.baud = 9600,
		.driver_enable = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), driver_enable_gpios),
		.receiver_enable = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), receiver_enable_gpios),
	};

	return omnimodbus_serial_zephyr(serial, DEVICE_DT_GET(DT_NODELABEL(uart1)), &line);
}
```

- **Program options:** `CONFIG_SERIAL`, `CONFIG_UART_INTERRUPT_DRIVEN`, and `CONFIG_GPIO` for the pins. The console must use another UART.
- **RS-485:** leave out a pin that your transceiver does not have, or both if it switches by itself. If the UART switches the direction in hardware, set `mode` to `OMNIMODBUS_SERIAL_RS485` and give no pins; few drivers can do this. The pins change in interrupts, so they cannot be on an expander behind I2C or SPI.
- **Echo:** with a receiver enable, the receiver is off while the port sends, so `local_echo` is refused together with it.
- **Clock:** above 19200 baud, a frame ends after 1.75 ms of silence. Set `CONFIG_SYS_CLOCK_TICKS_PER_SEC` to 2000 or more. With fewer ticks, replies come later.
- **Drivers for the PL011 and Ambiq:** with too few kernel ticks, the call that sends waits; see [exception 3](#exception-3-a-serial-line-on-zephyr-with-a-pl011-or-ambiq-uart).
- **Damaged characters:** the library asks the driver for parity, framing and overrun errors. The drivers of the Kinetis UART, as on the FRDM-K64F, and of the Renesas RA SAU would lose bytes by that, so `CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK` is off with them. Then only the checksum finds a damaged frame, and a frame whose only fault is a parity bit is accepted.
- **Buffer:** the port holds `CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE` bytes, 256 by default, until your program takes them. That is enough for the longest frame. The library wakes your thread when half of them are there. If more bytes follow, the thread then has 11 ms at 115200 baud before bytes are lost. A slower thread needs a larger buffer. A smaller one saves memory.
- **UART with a hardware buffer:** if it interrupts only after several characters, a frame seems to have gaps. Set `piece_gap_ms` to the time of these characters. It is 0 by default, and a pause inside a frame then ends it, unlike on Linux.
- **Old requests:** the port knows when each byte came in, so the slave does not need to look at a quiet line.
- **Line settings:** a UART driver that cannot change them keeps those of the devicetree. The library compares the two if the driver tells them. If it does not, nothing notices a difference.

## When a call can wait

| Call | Waits |
|---|---|
| A request such as `omnimodbus_read_holding_registers()` | For the reply, within the time limits of the client's settings |
| `omnimodbus_server_run()` | Until there is something to do, for at most the time that you give |
| Every other call of a client or server and its connection, also `omnimodbus_client_step()`, `omnimodbus_server_step()` and the calls that open and close | Never, with the three exceptions below |

Closing a serial port discards what is not sent yet, so that it does not wait for it. This is not verified with every Linux driver.

### Exception 1: the lookup of a host name

`omnimodbus_tcp_client()` waits for the name server if you give it a name. On Linux, the system sets the limit. On Zephyr, it is about 5 s. The lookup happens only there and only once: a new connection uses the addresses that were found.

**To avoid it,** give the address in numbers, or call `omnimodbus_tcp_client()` before your event loop starts.

### Exception 2: TCP on Zephyr without a free network buffer

When Zephyr's own network has no free buffer, it waits for one, although the library asked it not to. So a call that otherwise never waits can wait when it opens or closes a connection, sends or receives.

- **Limit:** each wait takes about `CONFIG_NET_TCP_PKT_ALLOC_TIMEOUT`. The default is 100 ms, and the shortest is 10 ms.
- **The waits add up:** one step serves all connections of a server, and each can wait. So a step of a server with many clients can need much longer. The same holds for a client that tries several addresses.
- **What to do:** set the option to 10, as the examples do, and give the network enough buffers (`CONFIG_NET_BUF_TX_COUNT`, `CONFIG_NET_PKT_TX_COUNT`).
- **If no buffer comes:** a send is tried again until the time limit of the request or reply. A connection that cannot be opened for this reason fails with `OMNIMODBUS_ERROR_SYSTEM` and `ENOBUFS`.

### Exception 3: a serial line on Zephyr with a PL011 or Ambiq UART

The drivers of these UARTs call the library in a loop when it begins to send. If the FIFO of the UART lasts less than two kernel ticks, the step that sends waits until the UART has taken the whole frame. That is the case at 2000 ticks per second with a FIFO of 16 characters above 176000 baud, or with a FIFO that is switched off.

- **Limit:** about the time of the frame on the line. If the UART stops, the wait ends 10 characters or 20 ms, whichever is longer, after the calculated end, and the request or the server ends with an error.
- **Other threads:** interrupts and threads that are more urgent than the one that sends still run. Less urgent ones do not.
- **With `local_echo`:** your thread cannot take the echo during the wait. The default buffer holds any echo. If you set `CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE` to less than the echo, a part of it is lost, and it counts as damaged.
- **To avoid it,** set a higher `CONFIG_SYS_CLOCK_TICKS_PER_SEC`.

Your own callbacks also count: while one runs, the server and all its clients wait.

## Your own event loop

One thread can run many clients and servers with the steps. A step takes what has arrived, sends what it can and returns. Then your program waits, together with everything else that it waits for, until there is something to do or the deadline has come:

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

This is for Linux. On Zephyr, call `zsock_poll()` in place of `poll()`; `omnimodbus_pollfd` is the right type for both.

- **Server:** use `omnimodbus_server_step()` with `omnimodbus_tcp_poll_entries()` and `omnimodbus_server_deadline()`. The array for `poll()` needs one entry for each slot. The deadline is often `OMNIMODBUS_NEVER`, when only a client can give the server something to do. A step of the server never returns `OMNIMODBUS_PENDING`: step again after each `poll()`.
- **Serial line:** use `omnimodbus_serial_poll_entries()` with a `struct pollfd` in place of `omnimodbus_tcp_poll_entries()`. Always step at the deadline: for a slave on Linux, it is never `OMNIMODBUS_NEVER`, and with `OMNIMODBUS_SERIAL_RTS` the port holds the line until you do.
- **Serial line on Zephyr:** the call needs `CONFIG_OMNIMODBUS_SERIAL_POLL` and takes a `struct zsock_pollfd`. [Settings for Zephyr](#settings-for-zephyr) has the options that go with it.
- Get the entries again after each step, because they change.

## Your own data functions

The ready-made tables serve arrays. If your data come from somewhere else, write a `struct omnimodbus_server_callbacks` and set it as `callbacks`. This one serves two registers and refuses everything else:

```c
#include <omnimodbus/server.h>

struct machine {
	uint16_t speed;
	uint16_t temperature;
};

static uint8_t read_registers(const struct omnimodbus_access *access, enum omnimodbus_table table,
			      uint16_t address, uint16_t quantity, uint16_t *registers)
{
	const struct machine *machine = access->context;
	const uint16_t values[2] = {machine->speed, machine->temperature};

	if (table != OMNIMODBUS_HOLDING_REGISTERS) {
		return OMNIMODBUS_ILLEGAL_FUNCTION;
	}
	if ((uint32_t)address + quantity > 2U) {
		return OMNIMODBUS_ILLEGAL_DATA_ADDRESS;
	}
	for (uint16_t i = 0; i < quantity; i++) {
		registers[i] = values[address + i];
	}
	return 0; /* done */
}

/* In the server settings: .callbacks = &machine_callbacks, .context = &your_machine */
const struct omnimodbus_server_callbacks machine_callbacks = {.read_registers = read_registers};
```

The callbacks run in the thread that calls the server, and all clients wait while one runs. These rules hold for `server.h` and for `omnimodbus_server_reply()`:

- Each callback gets the `struct omnimodbus_access` of the request: your own `context`, the unit, and the address of the client. The library passes it on and does not use it, so `peer` may be `NULL`.
- A function code whose callback is `NULL` is answered with exception 1. Codes 22 and 23 need both `read_registers` and `write_registers`. A server that sets a callback but does not offer all of its codes checks the function code before the call.
- A callback gets only a valid quantity and an address range inside 0 to 65535. It refuses the addresses that its own tables do not have.
- One request is one call for the whole block, also when it writes 123 registers. Codes 22 and 23 are the exception: code 22 makes a read and a write call, and code 23 a read, a write and a second read call.
- **A write callback that refuses must not have stored any part of the write**, because the client reads an exception as "nothing changed". The first read of code 23 only shows that the read is allowed, before anything is written. If the second one is refused all the same, the write stays.
- **Other function codes:** the callback `other_function` gets every code from 1 to 127 except 1 to 6, 15, 16, 17, 22 and 23. Those never reach it, also when their own callback is `NULL`. Without `other_function`, the client gets exception 1.

## Threads

The library has no global or static variables that change. You can use any number of clients, servers and connections at the same time, in any threads, without a lock, as long as each call has its own buffers and decoder. One `struct omnimodbus_client` or `struct omnimodbus_server`, with its `struct omnimodbus_tcp` or `struct omnimodbus_serial`, belongs to one thread at a time.

The library takes no lock, so your code protects what threads share:

- **A decoder or buffer** used by several threads needs a lock.
- **The data behind the callbacks**, also the arrays of the ready-made tables, needs a lock when anything else uses it. Hold it during a whole request, not in each callback, because codes 22 and 23 read and write in several callbacks. With `server.h`, take it in `begin` and release it in `end`, both in the settings. Otherwise hold it during the whole `omnimodbus_server_reply()` call. A request never waits, unless your callbacks do.

## Numbers of more than one register

Modbus has only registers of 16 bits. A device with a larger number chooses the order of its bytes, and its manual names that order. For a `float` that starts with the low register:

```c
#include <omnimodbus/convert.h>

float temperature(const uint16_t registers[2])
{
	return omnimodbus_get_float(registers, OMNIMODBUS_ORDER_CDAB);
}
```

## Settings for Zephyr

The library uses Zephyr's own socket calls, so your program does not need `CONFIG_POSIX_API`. Zephyr's defaults are too small for a server with several clients. For `n` clients at the same time:

| Setting | At least | If it is too small |
|---|---|---|
| `CONFIG_ZVFS_POLL_MAX` | `n` + 1; for a client 2 | `omnimodbus_server_open()` returns `OMNIMODBUS_ERROR_SYSTEM` with `ENOMEM`. Below 2, `CONFIG_OMNIMODBUS_TCP` is not available |
| `CONFIG_NET_MAX_CONTEXTS`, `CONFIG_NET_MAX_CONN` | `n` + 2 | A new client gets no connection. One is for listening and one for a client that the server refuses. Add some, because a closed connection keeps its place for a short time (`CONFIG_NET_TCP_TIME_WAIT_DELAY`) |

If other parts of the program use sockets, add theirs, too. With your own event loop, `CONFIG_ZVFS_POLL_MAX` counts all entries of one `zsock_poll()` call, and an entry that waits for sending and receiving counts twice.

- **Host names** need `CONFIG_DNS_RESOLVER` and the address of a name server. The lookup in `omnimodbus_tcp_client()` ends after about 5 s. Without the resolver, or with offloaded sockets such as those of the simulator, use addresses in numbers. If several threads look up names at the same time, raise `CONFIG_DNS_NUM_CONCUR_QUERIES`: with the default of 1, the second one gets `OMNIMODBUS_ERROR_SYSTEM` with `EAGAIN`.
- **Address with an interface**, such as `fe80::1%1`: the part after `%` is the number or the exact name of the interface.
- **Lost peers:** `CONFIG_NET_TCP_KEEPALIVE=y` lets the network find a peer that has gone without a word. The library then switches this on for each connection.
- **Serial lines in your own event loop:** `CONFIG_OMNIMODBUS_SERIAL_POLL` needs `CONFIG_ZVFS_EVENTFD`, and without a network also `CONFIG_ZVFS`. Each open port needs one of `CONFIG_ZVFS_EVENTFD_MAX`, which is 1 by default, and one of `CONFIG_ZVFS_POLL_MAX`.
- **Short waits:** set `CONFIG_NET_TCP_PKT_ALLOC_TIMEOUT=10`; [Exception 2](#exception-2-tcp-on-zephyr-without-a-free-network-buffer) says why.

## Your own connection

For a medium that the library does not have, there are two ways:

- **Keep `client.h` and `server.h`** and write a `struct omnimodbus_transport` for your medium. All their calls then work on it. [`transport.h`](../include/omnimodbus/transport.h) says what each function must do.
- **Use only the messages and frames.** Your code does the input, the output and the time limits. This part needs only a C99 compiler and `memcpy()`, `memcmp()` and `memset()`. The rest of this chapter is about this way.

### TCP client with your own connection

Build the PDU behind the space for the header, then finish the frame in place:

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

A result from 1 to 0x0B is the exception code that the server sent. The errors that the library itself finds start at 0x100.

### TCP server with your own connection

`omnimodbus_server_reply()` checks a request PDU, calls [your callbacks](#your-own-data-functions) for the data and writes the reply PDU:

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

### Serial master with your own port

Build the PDU at offset `OMNIMODBUS_RTU_HEADER_LENGTH` and call `omnimodbus_rtu_frame_finish()`, which adds the unit and the checksum. Its argument `unit_max` is the highest unit that you allow: `OMNIMODBUS_RTU_UNIT_MAX`, unless a device uses the reserved units 248 to 255. While you receive, `omnimodbus_rtu_reply_missing()` says how many bytes the reply still needs. Receive no more than that. When it returns 0, the reply has ended; if the line pauses earlier, the reply is damaged. For `OMNIMODBUS_RTU_LENGTH_UNKNOWN`, only a pause ends the reply. Then call `omnimodbus_rtu_reply_check()`, and give the PDU that it returns to `omnimodbus_reply_check()`.

- Discard received bytes before you send, and any echo of your own bytes.
- After `OMNIMODBUS_ERROR_UNIT_MISMATCH`, go on waiting until your timeout ends.
- After `OMNIMODBUS_ERROR_FRAME_TOO_LONG`, `OMNIMODBUS_ERROR_MALFORMED` or `OMNIMODBUS_ERROR_CHECKSUM` from `omnimodbus_rtu_reply_check()`, and after `OMNIMODBUS_ERROR_FUNCTION_MISMATCH` or `OMNIMODBUS_ERROR_MALFORMED` from `omnimodbus_reply_check()`, send nothing until your timeout ends. The reply may still come, and it would pass for the reply to a new request.
- Do not wait for a reply to a broadcast (unit 0).

### Serial slave with your own port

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
