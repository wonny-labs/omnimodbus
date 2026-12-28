# Getting started with OmniModbus

For a developer who wants to see the library work before writing a program. This page runs the [examples](../examples/README.md), on Linux and on Zephyr. After it, [write a client](client.md) or [a server](server.md) of your own.

All commands run in the folder of the library. First build it for Linux, as in the [quick start](../README.md#quick-start-on-linux); the programs are then in `build/`. The quick start also runs the tests; [Test OmniModbus](testing.md) says more.

Without the tools on your computer, use the [development container](build.md#development-container).

## TCP on Linux

The quick start runs the server and the client. More about the two:

- **The server** has 100 values in each table: coils, discrete inputs, holding registers and input registers. It listens only on the address that you give. With `127.0.0.1`, only programs on the same computer reach it. In WSL 2, run both programs inside WSL.
- **The client** writes the values, if you give any, and then reads. Without values, it only reads.
- **A real device:** give its address and leave out `-p`; the port is then 502. **Values change the registers of the device.**

Without an argument, each example prints its options.

## More examples on Linux

**One request of each kind.** With the server of the quick start running, this client reads and writes coils and registers, and shows how a server refuses a function code that it does not have:

```sh
build/examples/omnimodbus_requests 127.0.0.1 1502
```

The last lines show the refused codes:

```text
server ID: exception 1: illegal function
function code 43: exception 1: illegal function
```

**A device that comes and goes.** End the server, and start one with a simulated motor in its place:

```sh
build/examples/omnimodbus_own_data_server 127.0.0.1 1502
```

Read it once a second in a second terminal:

```sh
build/examples/omnimodbus_monitor 127.0.0.1 1502 0
```

It prints `20.0 degrees, motor off`. Set the speed of the motor in a third terminal, and the temperature rises:

```sh
build/examples/omnimodbus_tcp_client -p 1502 127.0.0.1 1500
```

Now end this server and start it again. The monitor reports the lost connection and goes on by itself. With `-v` in front of the address, it shows each frame.

**A client that does other work while it waits.** With one of the two servers running, this client reads register 0 once a second. It also shows each line that you type, at once, even if the server does not answer:

```sh
build/examples/omnimodbus_event_loop 127.0.0.1 1502 0
```

[Your own event loop](event-loop.md#your-own-event-loop) explains how.

## A serial line without hardware

Two pseudo terminals, which are serial ports inside the system, take the place of a cable. Use three terminals. The program in the first one is the line:

```sh
build/tests/omnimodbus_pty_pair
```

It prints its two ends, for example `serial line between /dev/pts/5 and /dev/pts/6`. Give one end to the slave, in the second terminal. It is unit 1:

```sh
build/examples/omnimodbus_rtu_slave -P none /dev/pts/5
```

Give the other end to the master, in the third terminal:

```sh
build/examples/omnimodbus_rtu_master -P none -a 10 /dev/pts/6 11 22 33
```

It prints the three registers, as the TCP client does. `-P none` switches the parity off, because pseudo terminals of Linux have none.

`omnimodbus_pty_pair` also delays the bytes as a real line does. Other programs that join two pseudo terminals, such as `socat`, do not. The slave then answers sooner than any real slave could, and the master drops the reply. In your own master, set [`ignores_baud`](serial-line.md#master) for such a line. For the example, `-b 115200` on both sides is enough for short requests.

**The same slave over TCP.** End a TCP server that still runs from above, and start the gateway in the third terminal. It passes TCP requests on to the serial line:

```sh
build/examples/omnimodbus_gateway -p 1502 -P none 127.0.0.1 /dev/pts/6
```

In a fourth terminal, give the unit of the slave, because a gateway can have several devices behind it:

```sh
build/examples/omnimodbus_tcp_client -p 1502 -u 1 -a 10 127.0.0.1 11 22 33
```

The top of its [source](../examples/gateway/linux.c) says what it forwards. While one request waits for the serial line, all TCP clients wait.

## A real serial port

This version was tested on pseudo terminals only, not yet with real serial ports or RS-485.

- **Port:** for example `/dev/ttyUSB0`. A user often needs a right for it; on Ubuntu, the group `dialout` has it.
- **Settings of the line:** `-b` for the baud rate, `-P` for the parity and `-s` for the stop bits. They must be those of the device. The defaults are 19200 baud, even parity and 1 stop bit.
- **Unit:** `-u`.
- **WSL 2** has no `/dev/ttyUSB0` until the USB adapter is passed through from Windows to WSL (not verified).

## Zephyr

You need Linux and a Zephyr environment in which Zephyr's own examples build, with `ZEPHYR_BASE` set. **TCP needs Zephyr 4.4 or later.** It is tested with 4.5.0.

### TCP on Zephyr

Build the server for the simulator and start it:

```sh
cmake -G Ninja -S examples/tcp_server/zephyr -B build-zephyr-server \
      -DBOARD=native_sim/native/64 -DZEPHYR_EXTRA_MODULES="$PWD" \
      -DCONFIG_EXAMPLE_PORT=1502
cmake --build build-zephyr-server
build-zephyr-server/zephyr/zephyr.exe
```

Then use the client for Linux from the quick start in a second terminal. The output is the same.

For the other direction, end this server and start the one for Linux:

```sh
build/examples/omnimodbus_tcp_server -p 1502 127.0.0.1
```

Then build the client for Zephyr's simulator and start it in a second terminal. It writes 1234 to register 5 and reads three registers from there. Its program does not end by itself; press Ctrl-C:

```sh
cmake -G Ninja -S examples/tcp_client/zephyr -B build-zephyr-client \
      -DBOARD=native_sim/native/64 -DZEPHYR_EXTRA_MODULES="$PWD" \
      -DCONFIG_EXAMPLE_PORT=1502 -DCONFIG_EXAMPLE_REGISTER=5 \
      -DCONFIG_EXAMPLE_VALUE=1234 -DCONFIG_EXAMPLE_QUANTITY=3
cmake --build build-zephyr-client
build-zephyr-client/zephyr/zephyr.exe
```

In the simulator, the examples use the network of the computer, so `127.0.0.1` is this computer.

**For a board with Ethernet** (not tried yet). For the NXP MIMXRT1060-EVKB, [Bench tests](bench.md#part-a-tcp-on-the-nxp-mimxrt1060-evkb) has all steps, with an address from DHCP. For another board:

1. Give its name as `BOARD`, and leave out `CONFIG_EXAMPLE_PORT` for port 502.
2. In `prj.conf` of the example, change the address of the board, `CONFIG_NET_CONFIG_MY_IPV4_ADDR`.
3. For the client, also set the address of the server, `CONFIG_EXAMPLE_ADDRESS`.

The file `Kconfig` of each example describes all its settings. The server listens only on the address of the board. **Everyone who reaches it can change the values.**

### A serial line on Zephyr

In the simulator, the serial line is a serial port of the computer. Start `build/tests/omnimodbus_pty_pair` as [above](#a-serial-line-without-hardware). Then build the slave and give it one end of the line, in a second terminal:

```sh
cmake -G Ninja -S examples/rtu_slave/zephyr -B build-zephyr-slave \
      -DBOARD=native_sim/native/64 -DZEPHYR_EXTRA_MODULES="$PWD"
cmake --build build-zephyr-slave
build-zephyr-slave/zephyr/zephyr.exe --modbus_port=/dev/pts/5
```

Use the master for Linux from above on the other end. For the other direction, build `examples/rtu_master/zephyr` in the same way, and give it the end of the master. Its settings begin with `CONFIG_EXAMPLE_`, like those of the TCP client.

**For a board** (not tried yet):

1. The file `boards/frdm_k64f.overlay` of each example is a pattern for the devicetree, which was never built: it names the UART and the two pins of an RS-485 transceiver. Write one with the name of your board, and leave out a pin that you do not need. A UART that also carries the console does not work.
2. Set the unit, baud rate, parity and stop bits, for example with `-DCONFIG_EXAMPLE_BAUD=9600` and `-DCONFIG_EXAMPLE_PARITY_NONE=y`. The defaults are those of the examples for Linux.
