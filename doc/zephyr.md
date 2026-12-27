# Use OmniModbus on Zephyr

For a developer of Zephyr firmware. The calls are the same as on Linux; this page has what differs: the settings of the network and the serial line. [Add OmniModbus to a build](build.md#zephyr) comes first, and [Getting started](getting-started.md#zephyr) runs the examples in Zephyr's simulator.

The library was not yet tested on a real board. The two code parts below, for the serial line, were not compiled as printed.

## TCP

The library uses Zephyr's own socket calls, so your program does not need `CONFIG_POSIX_API`. Zephyr's defaults are too small for a server with several clients. For `n` clients at the same time:

| Setting | At least | If it is too small |
|---|---|---|
| `CONFIG_ZVFS_POLL_MAX` | `n` + 1; for a client 2 | `omnimodbus_server_open()` returns `OMNIMODBUS_ERROR_SYSTEM` with `ENOMEM`. Below 2, `CONFIG_OMNIMODBUS_TCP` is not available |
| `CONFIG_NET_MAX_CONTEXTS`, `CONFIG_NET_MAX_CONN` | `n` + 2 | A new client gets no connection. One is for listening and one for a client that the server refuses. Add some, because a closed connection keeps its place for a short time (`CONFIG_NET_TCP_TIME_WAIT_DELAY`) |

If other parts of the program use sockets, add theirs, too. With your own event loop, `CONFIG_ZVFS_POLL_MAX` counts all entries of one `zsock_poll()` call, and an entry that waits for sending and receiving counts twice.

- **Host names** need `CONFIG_DNS_RESOLVER` and the address of a name server. The lookup in `omnimodbus_tcp_client()` ends after about 5 s. Without the resolver, or with offloaded sockets such as those of the simulator, use addresses in numbers. If several threads look up names at the same time, raise `CONFIG_DNS_NUM_CONCUR_QUERIES`: with the default of 1, the second one gets `OMNIMODBUS_ERROR_SYSTEM` with `EAGAIN`.
- **Address with an interface**, such as `fe80::1%1`: the part after `%` is the number or the exact name of the interface.
- **Lost peers:** `CONFIG_NET_TCP_KEEPALIVE=y` lets the network find a peer that has gone without a word. The library then switches this on for each connection.
- **Short waits:** set `CONFIG_NET_TCP_PKT_ALLOC_TIMEOUT=10`; [Exception 2](event-loop.md#exception-2-tcp-on-zephyr-without-a-free-network-buffer) says why.

## Serial line

Everything on the page about the [serial line](serial-line.md) holds, but the port has another header, and the library switches an RS-485 transceiver with two pins. The line comes from the devicetree, for example in an overlay:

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

- **Settings:** `CONFIG_SERIAL`, `CONFIG_UART_INTERRUPT_DRIVEN`, and `CONFIG_GPIO` for the pins. The console must use another UART.
- **RS-485 with pins:** keep the default mode, `OMNIMODBUS_SERIAL_RS232`, although the line is RS-485: the mode says only whether the UART driver switches the direction, and here the library does. Leave out a pin that your transceiver does not have, or both if it switches by itself. If the pins are missing or wrong, every request ends with `OMNIMODBUS_ERROR_TIMEOUT`. The pins change in interrupts, so they cannot be on an expander behind I2C or SPI.
- **RS-485 by the UART driver:** set `mode` to `OMNIMODBUS_SERIAL_RS485` and give no pins; with pins, `omnimodbus_serial_zephyr()` returns `OMNIMODBUS_ERROR_ARGUMENT`. Few drivers can do this. If yours refuses it, opening the port returns `OMNIMODBUS_ERROR_NOT_SUPPORTED`.
- **Echo:** with a receiver enable, the receiver is off while the port sends, so `local_echo` is refused together with it.
- **Clock:** above 19200 baud, a frame ends after 1.75 ms of silence. Set `CONFIG_SYS_CLOCK_TICKS_PER_SEC` to 2000 or more. With fewer ticks, replies come later.
- **Drivers for the PL011 and Ambiq:** with too few kernel ticks, the call that sends waits; see [exception 3](event-loop.md#exception-3-a-serial-line-on-zephyr-with-a-pl011-or-ambiq-uart).
- **Damaged characters:** the library asks the driver for parity, framing and overrun errors. The drivers of the Kinetis UART, as on the FRDM-K64F, and of the Renesas RA SAU would lose bytes by that, so `CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK` is off with them. Then only the checksum finds a damaged frame, and a frame whose only fault is a parity bit is accepted.
- **Buffer:** the port holds `CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE` bytes, 256 by default, until your program takes them. That is enough for the longest frame. The library wakes your thread when half of them are there. If more bytes follow, the thread then has 11 ms at 115200 baud before bytes are lost. A slower thread needs a larger buffer. A smaller one saves memory.
- **UART with a hardware buffer:** if it interrupts only after several characters, a frame seems to have gaps. Set `piece_gap_ms` to the time of these characters. It is 0 by default, and a pause inside a frame then ends it, unlike on Linux.
- **Old requests:** the port knows when each byte came in, so the slave does not need to look at a quiet line.
- **Line settings:** a UART driver that cannot change them keeps those of the devicetree. The library compares the two if the driver tells them. If it does not, nothing notices a difference.
- **In your own event loop:** `CONFIG_OMNIMODBUS_SERIAL_POLL` needs `CONFIG_ZVFS_EVENTFD`, and without a network also `CONFIG_ZVFS`. Each open port needs one of `CONFIG_ZVFS_EVENTFD_MAX`, which is 1 by default, and one of `CONFIG_ZVFS_POLL_MAX`.
