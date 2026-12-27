# Write a server

For a developer whose program offers data to Modbus clients. This page is about TCP. The slave of a serial line is the same server with the same data functions; [Use a serial line](serial-line.md#slave) has what differs.

**Modbus has no login and no encryption.** Everyone who reaches the server can read and change its data. Use it only on a protected network; [Security](../SECURITY.md) says more.

This program serves 100 holding registers to up to four clients at the same time:

```c
#include <omnimodbus/server.h>
#include <omnimodbus/tcp.h>
#include <stdio.h>
#include <string.h>

static uint16_t registers[100];
/* The array, the address of its first register, the number of registers. */
static struct omnimodbus_tables tables = {.holding_registers = {registers, 0, 100}};
static struct omnimodbus_server_connection connections[4]; /* one for each client */
static omnimodbus_pollfd entries[5];                       /* one more than connections */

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
	enum omnimodbus_result result = omnimodbus_tcp_server(&tcp, "127.0.0.1", OMNIMODBUS_TCP_PORT,
							  entries, 5);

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

[`examples/tcp_server`](../examples/tcp_server) is a whole program with all four tables and a command line. [Add OmniModbus to a build](build.md) comes before that.

## Address and port

- **Address:** the server listens only on the address that you write out, in numbers. `"127.0.0.1"` is for clients on the same computer, `"0.0.0.0"` for all IPv4 networks of the computer. An IPv6 server, for example on `"::"`, takes no IPv4 clients; open two servers for both.
- **Port:** on many systems, a port below 1024 needs a special right, and 502 is one. With port 0 the system chooses, and `omnimodbus_tcp_port()` tells the port.

## Data in arrays

With `omnimodbus_table_callbacks`, the data are up to four arrays in a `struct omnimodbus_tables`: coils, discrete inputs, holding registers and input registers.

- **Each array has a start address,** so the data can begin at 1000, for example, without a gap in memory.
- **What does not exist is refused:** exception 2 for an address outside an array, exception 1 for a table that you leave out.
- **Your program reads and writes the arrays** between two calls of the server. If another thread does so, it needs [a lock](event-loop.md#threads).
- **The tables answer every unit.** The *unit* is the address of a device, also called slave ID, and each request has one.

## Your own data functions

If your data come from somewhere else, write a `struct omnimodbus_server_callbacks` and set it as `callbacks`. This one serves two registers and refuses everything else:

```c
#include <omnimodbus/server.h>

struct machine {
	uint16_t speed;
	uint16_t temperature;
};

static enum omnimodbus_result read_registers(const struct omnimodbus_access *access,
					     enum omnimodbus_table table, uint16_t address,
					     uint16_t quantity, uint16_t *registers)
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
	return OMNIMODBUS_OK;
}

/* In the server settings: .callbacks = &machine_callbacks, .context = &your_machine */
const struct omnimodbus_server_callbacks machine_callbacks = {.read_registers = read_registers};
```

[`examples/machine`](../examples/machine/linux.c) is a whole program with such functions, also for a write that can be refused.

The callbacks run in the thread that calls the server, and all clients wait while one runs. These rules hold here and for [`omnimodbus_server_reply()`](own-connection.md#tcp-server-with-your-own-connection):

- Each callback gets the `struct omnimodbus_access` of the request: your own `context`, the unit, and the address of the client. The library passes it on and does not use it, so `peer` may be `NULL`.
- A function code whose callback is `NULL` is answered with exception 1. Codes 22 and 23 need both `read_registers` and `write_registers`. A server that sets a callback but does not offer all of its codes checks the function code before the call.
- A callback gets only a valid quantity and an address range inside 0 to 65535. It refuses the addresses that its own tables do not have.
- One request is one call for the whole block, also when it writes 123 registers. Codes 22 and 23 are the exception: code 22 makes a read and a write call, and code 23 a read, a write and a second read call.
- **A write callback that refuses must not have stored any part of the write**, because the client reads most exceptions as "nothing changed". A callback that hands the write on to another device, and does not know whether that device carried it out, returns `OMNIMODBUS_GATEWAY_TARGET_FAILED`. The first read of code 23 only shows that the read is allowed, before anything is written. If the second one is refused all the same, the write stays.
- **Other function codes:** the callback `other_function` gets every code from 1 to 127 except 1 to 6, 15, 16, 17, 22 and 23. Those never reach it, also when their own callback is `NULL`. Without `other_function`, the client gets exception 1.

## Clients

- **Which may connect:** set `accept` in the settings. It sees the address of a new client before anything is read from it. This is no login: whoever has an allowed address gets in.
- **More clients than connections:** a new client gets the place of the one that has had no request for the longest time, if that was at least 60 s. Otherwise it is refused.
- **Slow and silent clients:** a client loses its connection when a request does not end 5 s after its first byte, or when a reply cannot be sent within 5 s. A client without requests stays connected, unless you set `idle_ms` or a new client needs its place.
- **Clients that never read:** the system also takes replies for them, often some megabytes. Until these buffers are full, the server cannot notice it, and the client counts as one without requests.

`struct omnimodbus_server_settings` has all limits; the [API reference](api.md#serverh) lists them.

## Failures

A fault of one client closes only its connection. If `omnimodbus_server_run()` returns anything but `OMNIMODBUS_OK`, no new client can come any more: close the server and open it again. After `OMNIMODBUS_ERROR_SYSTEM`, `tcp.transport.system_error` has the `errno` value.

## Next

- [Your own event loop](event-loop.md#your-own-event-loop), if the same thread has other work to wait for.
- [Zephyr](zephyr.md#tcp): the network needs larger settings for a server with several clients.
