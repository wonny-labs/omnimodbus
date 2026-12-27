# Use a serial line

For a developer who writes the master or a slave of a Modbus RTU (Remote Terminal Unit) line, the binary form of Modbus on a serial line. A *unit* is the address of a device on the line, also called slave ID. The programs are for Linux; [on Zephyr](zephyr.md#serial-line), only the way to name the port differs.

**Most USB RS-485 adapters need `OMB_SERIAL_NORMAL`,** the default, because they switch the direction themselves. For other lines, see [The serial mode](#the-serial-mode).

**Modbus has no login and no encryption.** Use a client or server only on a protected network; [Security](../SECURITY.md) says more.

[Getting started](getting-started.md#a-serial-line-without-hardware) shows how to try a line without hardware. The library is tested on simulated lines only, not yet with real serial ports or RS-485.

## Master

A master is the same client on another transport. All calls, the settings and the notes of the [client guide](client.md) hold, apart from what this page says.

```c
#include <omnimodbus/client.h>
#include <omnimodbus/serial_linux.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
	const struct omb_serial_settings line = {.baud = 9600, .parity = OMB_PARITY_EVEN};
	struct omb_serial serial;
	struct omb_client client = {0};
	uint16_t values[2];
	enum omb_result result = omb_serial_linux_init(&serial, "/dev/ttyUSB0", &line);

	if (result == OMB_OK) {
		result = omb_client_open(&client, &serial.transport, NULL);
	}
	if (result == OMB_OK) {
		/* Unit 17, two registers from address 100. */
		result = omb_read_holding_registers(&client, 17, 100, 2, values);
	}
	if (result == OMB_OK) {
		printf("%u %u\n", values[0], values[1]);
	} else {
		fprintf(stderr, "%s\n", omb_result_text(result));
	}
	if (result == OMB_ERROR_SYSTEM) {
		/* For example that there is no such port. */
		fprintf(stderr, "%s\n", strerror(serial.transport.system_error));
	}
	omb_client_close(&client);
	return result == OMB_OK ? 0 : 1;
}
```

[`examples/rtu_master`](../examples/rtu_master) is a whole program with a command line.

- **Line settings:** all devices on a line need the same. The defaults are those of the specification: 19200 baud, even parity, 1 stop bit. If the driver cannot do what you set, `omb_client_open()` returns `OMB_ERROR_NOT_SUPPORTED`. With the setting [`reconnect`](errors.md#connect-again), it returns `OMB_OK` all the same, and each request returns the error.
- **RS-485:** `mode` says in which mode the UART is used. See [The serial mode](#the-serial-mode).
- **Unit:** 1 to 247. A write to unit 0, `OMB_RTU_BROADCAST`, goes to all slaves. None of them replies, so `OMB_OK` then says only that it was sent. The specification reserves the units 248 to 255; if a device uses one all the same, set `unit_max` to 255 in the settings of the client.
- **Time for the reply:** set `reply_ms` longer than the slowest device needs. RTU has no transaction identifier, so a reply that comes later can pass for the reply to the next request. It must also be longer than both RTS delays together.
- **After a damaged reply**, the call returns at once, but the next request goes out only when the time for the reply is over. Until then, the right reply could still come. Keep the client open: closing it forgets this wait.
- **Echo:** some RS-485 circuits return the sent bytes. Set `local_echo` for them. Without it, the echo of code 5 or 6 can pass for the reply, although no device may have carried out the write.
- **USB adapters** can hold bytes back for up to 16 ms, so a pause of up to 20 ms inside a reply is accepted. `piece_gap_ms` changes this.
- **Lines that ignore the baud rate:** set `ignores_baud` for a simulator, for two pseudo terminals that `socat` joins, and for a device with a USB port of its own (CDC ACM). Such a slave can answer before the request could have left a real port. Without the setting, the master drops this reply, and the request ends with `OMB_ERROR_TIMEOUT`. Do not set it for a real line: an echo that you do not expect can then pass for the reply to code 5 or 6.
- **One program for each port, on Linux:** two would take bytes from each other. While the library has the port open, another program that opens it gets the `errno` value `EBUSY`, and so does the library if the other one has reserved the port in the same way (`TIOCEXCL`). Two cases are not noticed: a program that runs as root, and one that had the port open before without reserving it. Such a root program can end the reservation: if it closes the port with `TIOCNXCL` before, other programs can open the port again although the first one still has it. The library ends only a reservation of its own, where the system can tell (`TIOCGEXCL`).
- **After a killed program,** a pseudo terminal, for example of `socat`, can stay reserved until its other end is closed. `omb_client_close()` and `omb_server_close()` release the port. A real port is free when the program has ended.

## Slave

A slave is the same server on another transport. The tables, your own data functions and `begin` and `end` work as [on TCP](server.md).

```c
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/server.h>
#include <stdio.h>
#include <string.h>

static uint16_t registers[100];
static struct omb_tables tables = {.holding_registers = {registers, 0, 100}};
static struct omb_server_connection connection; /* one, because there is one line */

int main(void)
{
	const struct omb_serial_settings line = {.baud = 9600, .parity = OMB_PARITY_EVEN};
	const struct omb_server_settings settings = {
		.callbacks = &omb_table_callbacks,
		.context = &tables,
		.connections = &connection,
		.connection_count = 1,
		.unit = 17,
	};
	struct omb_serial serial;
	struct omb_server server = {0};
	enum omb_result result = omb_serial_linux_init(&serial, "/dev/ttyUSB0", &line);

	if (result == OMB_OK) {
		result = omb_server_open(&server, &serial.transport, &settings);
	}
	while (result == OMB_OK) {
		/* Your own work, for much less than half a second. */
		result = omb_server_run(&server, 1000);
	}
	fprintf(stderr, "%s\n", omb_result_text(result));
	if (result == OMB_ERROR_SYSTEM) {
		/* For example that there is no such port. */
		fprintf(stderr, "%s\n", strerror(serial.transport.system_error));
	}
	omb_server_close(&server);
	return 1;
}
```

[`examples/rtu_slave`](../examples/rtu_slave) is a whole program with all four tables and a command line. The line settings, RS-485 and USB adapters are as for the [master](#master).

- **Unit:** needed, 1 to 247, and different for each slave on the line. For one of the reserved units 248 to 255, set `unit_max` to 255 too. The slave ignores requests to other units. It carries out writes to unit 0, the broadcast, and never replies to them. Your data functions see which unit a request has.
- **Old requests are dropped.** A reply that comes too late would disturb the other units. So a reply begins at most 500 ms after the request, or not at all; `request_age_ms` changes this. With RS-485, the delay before the first bit comes on top. Linux does not tell when a byte came in, so the slave counts from its last look at the line, and looks at least every 250 ms. If your program or a data function takes longer than about 200 ms, the slave can drop a request that is still in time. It does not look while it replies, so with long replies at 4800 baud or below, a program that is busy when the reply ends can also lose the next request; a longer `request_age_ms` prevents this. **A write whose data function took too long is carried out without a reply.**
- **Damaged bytes** are dropped, together with everything up to the next pause of 20 ms. The slave also waits for such a pause after it opens the port.
- **Echo:** set `local_echo` if the line returns the sent bytes. Without it, the slave takes its own reply to code 5, 6 or 22 for a new request, and writes again for ever.
- **Failures:** `omb_server_open()` reports a port that does not open. If the port fails later, for example because the adapter was pulled out, or if a reply has not left within 5 s, `omb_server_run()` returns an error. The latter also happens if your program does not call it for 5 s after a reply has begun. Then close the server and open it again.

## The serial mode

`mode` is the mode in which the UART is used. An RS-485 transceiver either sends or receives, so on RS-485 something has to switch it. The library cannot find out what your line needs:

| Your port | `mode` |
|---|---|
| RS-232, or RS-485 with an adapter that switches by itself, as most USB adapters do | `OMB_SERIAL_NORMAL`, the default: the ordinary UART mode. The library does not touch the direction |
| RS-485 with a transceiver on RTS, and the driver has an RS-485 mode | `OMB_SERIAL_RS485`: that mode of the driver |
| The same, but the driver has none | [`OMB_SERIAL_RTS`](#rs-485-without-the-help-of-the-driver): the library toggles RTS |
| RS-485 with a transceiver on a GPIO | `OMB_SERIAL_RTS` with `set_direction`: the library calls your function |

On Zephyr, there is no `OMB_SERIAL_RTS`. With `OMB_SERIAL_NORMAL`, the library drives the DE and RE GPIOs if you name them; see [Zephyr](zephyr.md#serial-line).

A wrong choice shows like this:

- **Every request ends with `OMB_ERROR_TIMEOUT`:** nothing switches the transceiver. A wrong unit or baud rate gives the same result.
- **Opening the port, or with `reconnect` each request, returns `OMB_ERROR_NOT_SUPPORTED`:** the driver has no RS-485 mode. If the adapter switches by itself, use the default; otherwise use `OMB_SERIAL_RTS`.

## RS-485 without the help of the driver

This is for Linux, for master and slave. With `OMB_SERIAL_RTS`, the library itself makes RTS high before it sends, and low when the last bit has left. Use it with RTS only if `OMB_SERIAL_RS485` does not work. It is not yet tested with a real transceiver.

```c
#include <omnimodbus/serial_linux.h>

const struct omb_serial_settings line = {
	.baud = 9600,
	.mode = OMB_SERIAL_RTS,
	.rts_after_ms = 1,
};
```

- **It is less exact.** The line is released up to about 2 ms after the last bit, or later on a busy computer. The start of a reply that comes earlier is lost. If requests time out, check first whether the device can wait longer before it replies.
- **Level:** if your circuit sends while RTS is low, set `rts_on_send` to `OMB_RTS_LOW`.
- **Delays:** `rts_before_ms` gives the transceiver time to switch on. Set `rts_after_ms` if the last characters of your frames are cut off: some drivers, often those of USB adapters, cannot tell when the last bit has left.
- **Step on time.** With your own event loop, step at the deadline: until then, the port holds the line, and no other device can send. The blocking calls do this by themselves.
- **When it cannot release the line:** if the program is killed while it sends, the line can stay taken until the port is opened again. With RTS high while sending, the system usually makes RTS low by itself.
- **Another pin than RTS:** set `set_direction` to your own function, for example for a GPIO. The library calls it with `true` before it sends and with `false` after that, and when the port opens. It returns 0, or an `errno` value, and must not wait. If it cannot switch to receiving, also when the port closes, your program must release the line itself.
- **Closing while the port sends** releases the line at once and cuts the frame off.
- **`OMB_ERROR_NOT_SUPPORTED`** means that the port has no RTS that a program can switch, or that the driver switches already, for example because the devicetree says so. Then use `OMB_SERIAL_RS485`.
