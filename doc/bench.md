# Bench tests of OmniModbus

For the developer who runs the library on real serial ports and RS-485 and sends the results back. It says how to wire, build, run, check and record each test. These are the bench runs of step 13 of the [design](design.md#10-tests-and-steps), for SER-1, SER-6, API-7 and QUA-9 of the [requirements](requirements.md). Owner of this page: the maintainers.

**Status: no test on this page has been run on hardware.** Run on macOS pseudo terminals, without parity: the T1 commands; the T9 commands; in T2, only 9600 and 115200 baud with 1 stop bit and 19200 with 2; the other unit of T3; 50 runs of the T4 loop at 115200. Nothing else was run; its expected output is from the source.

## 1. What you need

- Two USB RS-485 adapters, at least one with an FTDI chip, and wires.
- A Linux PC, or Windows with WSL 2. Install the build tools as in the [quick start](../README.md#quick-start-on-linux).
- A logic analyser for T5, T7, T8 and T12. Without one, mark the timing parts "not run".
- Optional: a Zephyr board with a free UART (not the console) and an RS-485 transceiver, for T10 to T12.

Some tests need more than plain USB adapters. Mark them "not run" if you do not have it:

| Test | Needs | Why |
|---|---|---|
| T7 kernel RS-485 | A serial port whose Linux driver supports RS-485 | The FTDI driver has no RS-485 support ([source](https://github.com/torvalds/linux/blob/master/drivers/usb/serial/ftdi_sio.c), read 2026-12-26), so `-r` is refused there |
| T8 library RTS | A port whose RTS signal you can probe, and drive the transceiver with | Adapters that switch direction themselves ignore RTS |
| T9 echo | An adapter or transceiver that returns the sent bytes, for example with its receiver always enabled | |

**The examples write registers. Put only the two test ends on the line, never a real device.**

## 2. Set up

1. **Before you wire for T5, T7, T8 or T12:**
   - Connect only logic-level signals (3.3 V or 5 V, matching the transceiver and the analyser) to RTS and the analyser, never an RS-232 port directly.
   - Probe the logic side of the transceiver (RO, DI, DE), not A and B, unless the analyser is rated for them.
   - For T7, T8 and T12, keep A and B disconnected at first. Check with the analyser that DE is inactive while the port is idle and active while it sends; connect the line only then. With the wrong level, both ends drive the line.
   - If the level is wrong, do not connect the line: add an inverter (T7, T8), or change `GPIO_ACTIVE_HIGH` or `_LOW` in the overlay (T12). Without that, mark the test "not run".
2. **Wire** A to A, B to B, and ground to ground. Vendors name A and B differently: if nothing arrives, swap them (not verified). Terminate the line as your adapters describe (not verified for short bench wires).
3. **WSL 2 only:** pass both adapters from Windows to WSL with [usbipd-win](https://learn.microsoft.com/en-us/windows/wsl/connect-usb). After installing it, in PowerShell:

   ```powershell
   usbipd list
   usbipd bind --busid <busid>          # as administrator, once
   usbipd attach --wsl --busid <busid>
   ```

   In WSL, `lsusb` shows the adapter. That `/dev/ttyUSB0` then appears with the WSL kernel is not verified. USB forwarding may also change the timing (not verified), so note that you used WSL.
4. **Right to open the ports:** on Ubuntu, `sudo usermod -aG dialout $USER`, then log in again.
5. **Build** in the folder of the library. For T6 and T11, install libmodbus first (Ubuntu or Debian):

   ```sh
   sudo apt install libmodbus-dev
   cmake -S . -B build
   cmake --build build
   ctest --test-dir build --output-on-failure
   ```

   All tests must pass before you continue.
6. **Record the setup**, and keep each terminal session in a file (`script bench-2.log` and so on in the other terminals):

   ```sh
   script bench-1.log
   git rev-parse HEAD
   uname -a
   lsusb
   ls -l /dev/serial/by-id/
   cat /sys/bus/usb-serial/devices/ttyUSB0/latency_timer   # FTDI only; repeat for ttyUSB1
   dpkg -s libmodbus-dev | grep Version
   ```

7. **Set the names** that the tests use. Adapter `A` is the master's end and `B` the slave's end:

   ```sh
   M=build/examples/omnimodbus_rtu_master
   S=build/examples/omnimodbus_rtu_slave
   A=/dev/ttyUSB0
   B=/dev/ttyUSB1
   ```

   Set them in each terminal. Both programs print their options when started without arguments. Start the slave first, and wait a second before the master. Ctrl-C ends the slave.

## 3. Tests on Linux

A master run without error returns 0, a failed one 1, a wrong command line 2 (`echo $?`). The slave's holding register *n* starts with the value 10·*n*, for *n* from 0 to 99.

### T1 First exchange

```sh
$S $B                        # terminal 1
$M -a 10 $A 11 22 33         # terminal 2
$M -a 20 $A
```

- **Expected:** the slave prints `unit 1 on /dev/ttyUSB1; Ctrl-C ends it`. The first run prints `10: 11`, `11: 22`, `12: 33`, the second `20: 200`.
- **Pass:** exactly this output. **Record:** output; which adapter is A.

### T2 Line settings (SER-1)

Stop the slave of T1. In one terminal:

```sh
try() {   # options for both ends
  $S "$@" $B >/dev/null & s=$!
  sleep 1
  echo "$*: $($M "$@" -n 100 $A $(seq 1 100) 2>&1 | tail -1)"
  kill $s; wait $s 2>/dev/null
}
for b in 9600 19200 115200; do for p in even odd none; do try -b $b -P $p; done; done
try -b 19200 -P none -s 2
try -b 19200 -P even -s 2
try -b 250000                # a rate without a standard name
```

- **Expected:** each line ends with `99: 100`.
- **Pass:** all 12 lines. A refused setting shows `not supported by the driver`. **Record:** all lines.
- **Limit:** both ends are this library. SER-1 asks for interop at these settings, and the libmodbus programs of the repository use only 115200 baud without parity.

### T3 Wrong unit and wrong settings (SER-4)

```sh
$S -b 19200 -P even $B       # terminal 1
time $M -u 2 $A              # another unit
$M -P odd $A                 # wrong parity
$M -b 9600 $A                # wrong baud rate
$M $A                        # the line still works
```

- **Expected:** `time limit passed` three times, the first after about 1 s (the default time for a reply), then `0: 0`.
- **Pass:** as expected. If the run with `-P odd` prints a value or `error on the serial line`, the driver may not report parity errors. **Record:** outputs and the `real` time.

### T4 Long frames and many runs (SER-3)

```sh
$S -b 115200 $B              # terminal 1
n=1000; fail=0
for i in $(seq $n); do
  $M -b 115200 -n 100 $A $(seq 1 100) >/dev/null || fail=$((fail+1))
done
echo "$fail of $n failed"
```

- **Expected:** `0 of 1000 failed`.
- **Pass:** no failure. Repeat with `-b 9600` on both ends and `n=100`. **Record:** both counts and each different error text.

### T5 Reply timing (SER-2)

Capture RO and DI of a transceiver with the analyser (section 2), decoded as serial data, during `$M -b <rate> -a 10 $A 11 22 33` against a slave at the same rate, for 9600 and 115200. The run sends two requests: a write and a read.

- **Expected:** each reply starts at least 3.5 characters after its request (about 4.0 ms at 9600 baud with parity), or 1.75 ms above 19200 baud. The same silence lies between the first reply and the second request. USB adapters add delay.
- **Pass:** no gap is shorter than that, and every run succeeds. **Record:** the captures; the two gaps; the longest pause inside a frame.

### T6 Interop with libmodbus on a real line (QUA-9, SER-5)

These programs use 115200 baud, no parity and unit 17, and need adapters that switch direction themselves without echo. Start the slave anew before each run of a master, because the tests expect fresh data.

Our master, libmodbus slave:

```sh
build/tests/omnimodbus_interop_libmodbus_slave $B     # terminal 1
build/tests/omnimodbus_interop_client $A 17           # terminal 2
```

libmodbus master, our slave:

```sh
build/tests/omnimodbus_interop_server -d $B 17                 # terminal 1
build/tests/omnimodbus_interop_libmodbus_client $A 17          # terminal 2
```

- **Expected:** one `ok` line for each test, then `11 tests, 0 failed checks` for the first pair and `10 tests, 0 failed checks` for the second. They include a broadcast and a request to another unit.
- **Pass:** no `FAILED` line, exit code 0. **Record:** the whole output of both pairs.

### T7 RS-485 switched by the kernel (SER-6)

Use a port from the table in section 1 as `$A` or `$B`, with a transceiver that its RTS controls, and give that end `-r`:

```sh
$S -b 9600 $B                  # terminal 1; add -r if B is that port
$M -r -b 9600 -a 10 $A 11 22 33
```

Repeat at 115200. Capture DE, DI and RO.

- **Expected:** the same three registers as in T1. On a port without support, `not supported by the driver` (the slave adds the device name).
- **Pass:** the direction switches to sending before the first start bit, back after the last stop bit, and before the reply starts, at both rates; every run succeeds.
- **Record:** port and driver, output, captures, the time from the last stop bit to the release. The driver keeps the RS-485 mode after the program ends.

To record the FTDI result, also run `$M -r $A` with the FTDI adapter as A: expected `not supported by the driver`.

### T8 RS-485 switched by the library (API-7)

`-t` makes the library set RTS itself. **Run T8 before T7 on the same port:** the driver keeps the RS-485 mode of T7, and `-t` is then refused with `not supported by the driver`. Switching the mode off again is not verified. Without T7 before it, this text means that the port has no RTS a program can switch, or that its RS-485 mode is on already, for example from the devicetree.

Give `-t` to the end whose RTS you probe:

```sh
$S -b 9600 $B                  # terminal 1
$M -t -b 9600 -a 10 $A 11 22 33
for i in $(seq 100); do $M -t -b 9600 $A >/dev/null || echo fail; done
```

Repeat at 19200 and 115200, on both ends.

- **Level:** on TTL-level adapters the RTS pin is low while RTS is set (from the signal's definition; check with the analyser, not verified). The examples cannot choose the level or the delays, so a transceiver that needs the other level needs an inverter.
- **Expected:** the registers as in T1; no `fail`. The line is released up to about 2 ms after the last bit, so at 115200 baud a fast reply can lose its start and give an error.
- **Pass:** RTS is set before the first start bit and released after the last stop bit; no `fail` at 9600. At 19200 and 115200 there is no pass limit, only the count, because of the 2 ms. **Record:** DE, DI and RO captures, the release delay, the count of `fail`, the level of RTS after the program ended, and whether the last characters were cut off.

### T9 Local echo (SER-7)

Say which end echoes. Give `-e` to each end that does:

```sh
$S -e $B                       # terminal 1
$M -e -a 10 $A 11 22 33        # expected: the three registers
$M -a 10 $A 11 22 33           # on an echoing end, without -e
```

And on a line without echo: `$M -e -a 10 $A 11 22 33`.

- **Expected:** with the right setting, the registers. Echo without `-e`: `wrong checksum`. `-e` without echo: `error on the serial line`. These two texts come from a simulated line; `time limit passed` is also possible.
- **Pass:** the registers with the right setting, any error with each wrong one. Then run the loop of T4 with `-e`: no failure. **Record:** outputs, and what causes the echo.

## 4. Tests with a Zephyr board

No board is chosen or tried. You need a Zephyr 4.5 environment with `ZEPHYR_BASE` set, and you must adapt:

- **Devicetree:** for each of `examples/rtu_slave/zephyr` and `examples/rtu_master/zephyr`, write `boards/<board>.overlay`. The node `zephyr,user` needs `serial` (your UART) and, as your transceiver needs, `driver-enable-gpios` and `receiver-enable-gpios`. `boards/frdm_k64f.overlay` is a pattern that was never built.
- **Line:** `CONFIG_EXAMPLE_BAUD` (19200), `CONFIG_EXAMPLE_PARITY_EVEN`, `_ODD` or `_NONE` (even), `CONFIG_EXAMPLE_STOP_BITS` (1), `CONFIG_EXAMPLE_UNIT` (1). Above 19200 baud, `CONFIG_SYS_CLOCK_TICKS_PER_SEC` of 2000 or more.
- **If frames are lost:** for a UART that hands over bytes in groups, set `CONFIG_EXAMPLE_PIECE_GAP_MS`, and record the value.

The console must be on another UART. See the [user guide](user-guide.md#serial-line-on-zephyr).

### T10 Zephyr slave, Linux master

```sh
cmake -G Ninja -S examples/rtu_slave/zephyr -B build-board-slave \
      -DBOARD=<board> -DZEPHYR_EXTRA_MODULES="$PWD"
cmake --build build-board-slave
west flash -d build-board-slave
```

`west flash` for a folder made with `cmake` is not verified; use your board's way if it fails.

1. With the build above (19200 baud), run `$M -a 10 $A 11 22 33` and `$M -a 20 $A`.
2. Build again with `-DCONFIG_EXAMPLE_BAUD=115200 -DCONFIG_SYS_CLOCK_TICKS_PER_SEC=2000`, flash, and run the loop of T4.

- **Expected:** the board's console prints `unit 1 at 19200 baud`, then `unit 1 at 115200 baud`; the Linux master prints what T1 shows; `0 of 1000 failed`.
- **Pass:** as expected. **Record:** board, overlay, build options, console and master output. With the second build, also try `$M -b 115200 -P odd $A`: expected `time limit passed`. With the Kinetis UART or the Renesas RA SAU the board replies all the same, as SER-4 says, and the master reports an error; the analyser shows the reply.

### T11 Zephyr master, libmodbus slave (QUA-9)

Start `build/tests/omnimodbus_interop_libmodbus_slave $A` anew, then build, flash and reset:

```sh
cmake -G Ninja -S examples/rtu_master/zephyr -B build-board-master \
      -DBOARD=<board> -DZEPHYR_EXTRA_MODULES="$PWD" \
      -DCONFIG_EXAMPLE_UNIT=17 -DCONFIG_EXAMPLE_BAUD=115200 -DCONFIG_EXAMPLE_PARITY_NONE=y \
      -DCONFIG_EXAMPLE_VALUE=1234 -DCONFIG_SYS_CLOCK_TICKS_PER_SEC=2000
cmake --build build-board-master
west flash -d build-board-master
```

- **Expected** on the board's console: `0: 1234`, `1: 0`, `2: 0`, `3: 0`. A failure prints the error text and `(errno N)`. The program runs once; reset the board to run it again.
- **Pass:** as expected, five resets in a row. **Record:** board, build options, console output.

### T12 Direction pins on Zephyr (SER-6)

Capture DE, DI and RO at both rates:

- **9600:** build T10 with `-DCONFIG_EXAMPLE_BAUD=9600` and run `$M -b 9600 $A`. For the Zephyr master, build `rtu_master` with that option only, run `$S -b 9600 $A`, then reset the board.
- **115200:** use the second build of T10, or T11.

- **Pass:** the driver is on before the first start bit, off after the last stop bit, and off before the other end starts to send. **Record:** captures, the time from the last stop bit to the release, the tick rate.

## 5. What these tests do not cover

- SER-1 as interop at all settings: no program of the repository runs libmodbus at other than 115200 baud without parity.
- A libmodbus master against a Zephyr slave: the libmodbus master needs larger tables than the example slave has.
- SER-6 on Linux stays open without a serial port whose driver supports RS-485.
- pymodbus (QUA-9, for what libmodbus does not offer): no step of this page runs it.
- RTS delays, the RTS low level and a caller's own direction function (API-7): the examples have no option for them.
- Long fuzzing, the other part of step 13, needs no hardware.

## 6. Record

Copy this table, fill it in, and send it back with the `bench-*.log` files (end each with `exit`), the analyser captures and your overlay files. For a failure, add the exact command and its whole output.

Date: ____  Commit: ____  PC and kernel: ____  WSL: yes / no  
Adapter A: ____  Adapter B: ____  Cable and termination: ____  Board: ____

| Test | Requirement | Result: pass, fail, not run | Measured values, notes |
|---|---|---|---|
| T1 first exchange | – | | |
| T2 line settings | SER-1 | | lines passed: __ of 12 |
| T3 wrong unit and settings | SER-4 | | |
| T4 many runs | SER-3 | | failed: __ at 115200, __ at 9600 |
| T5 reply timing | SER-2 | | gaps: __ |
| T6 libmodbus | QUA-9, SER-5 | | |
| T7 kernel RS-485 | SER-6 | | release after __ |
| T8 library RTS | API-7 | | release after __, fails: __ |
| T9 echo | SER-7 | | |
| T10 Zephyr slave | QUA-9 | | |
| T11 Zephyr master | QUA-9 | | |
| T12 Zephyr pins | SER-6 | | release after __ |
