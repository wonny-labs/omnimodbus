# Bench tests of OmniModbus

For the developer who runs the library on real hardware and sends the results back. It says how to wire, build, run, check and record each test. **Part A** is TCP on a Zephyr board and needs the board, a J-Link, cables and a PC with macOS, Linux, or Windows with WSL 2. **Part B**, sections 1 to 6, is the serial line and RS-485: the bench runs that the [design](design.md#before-10) lists as open before 1.0, for SER-1, SER-6, API-7 and QUA-9 of the [requirements](requirements.md). Each part stands alone. Owner of this page: the maintainers.

**Status: no test on this page has been run on hardware.** Part A says for each test where its expected output comes from. For part B, these were run on macOS pseudo terminals, without parity: the T1 commands; the T9 commands; in T2, only 9600 and 115200 baud with 1 stop bit and 19200 with 2; the other unit of T3; 50 runs of the T4 loop at 115200. Nothing else of part B was run; its expected output is from the source.

## Part A. TCP on the NXP MIMXRT1060-EVKB

The commands are for this board, `mimxrt1060_evk@B/mimxrt1062/qspi` in Zephyr. The programs were built for it with Zephyr 4.5.0, but **never flashed or run on it**. The names of connectors, jumpers and buttons come from NXP's *MIMXRT1060-EVKB Board User Manual* (MIMXRT1060-EVKBUM, revision 0), which [NXP's page of the board](https://www.nxp.com/design/development-boards/i-mx-evaluation-and-development-boards/i-mx-rt1060-evaluation-kit:MIMXRT1060-EVKB) offers. [Zephyr's page of the board](https://docs.zephyrproject.org/4.5.0/boards/nxp/mimxrt1060_evk/doc/index.html) names the USB connector, the console jumpers, the boot switches and the reset button of revision A; on the EVKB, those names belong to other parts.

You need:

- the board, a micro-USB cable and a network cable;
- a SEGGER J-Link with a 20-pin cable, and [SEGGER's J-Link software](https://www.segger.com/downloads/jlink/) V9.32 or later, so that a failed flashing gives a failing exit code; some older versions also [take the wrong flash type](https://kb.segger.com/NXP_i.MX_RT1060);
- a Mac or Linux PC, or Windows with [WSL 2](#windows-with-wsl-2);
- on that PC, also in WSL 2, the build tools of the [quick start](../README.md#quick-start-on-linux), and `nc`; `screen` for the console on a Mac or Linux PC;
- a Zephyr 4.5 environment with the NXP HAL module and `ZEPHYR_BASE` set, or the [development container](build.md#development-container). With the container, run the `cmake` commands for the board in it, and all others outside. On Linux or WSL 2 with x86-64, the `JLinkExe` commands can also run in the container, which has [J-Link](build.md#j-link); this was not tried.

**Everyone on the network can change the values of the example server. Use a network that you trust, and no real device.**

### A1. Set up

1. **Wire,** with the USB cable unplugged:
   - Remove the jumpers J9 and J10. They connect the debug probe on the board to the processor, and the J-Link takes its place.
   - Connect the J-Link to J2, the 20-pin connector. Pin 1 of the cable goes to pin 1 of J2.
   - Connect the Ethernet socket J43 to the router or switch of the PC, which must give addresses by DHCP. For a cable straight to the PC, see [Fixed addresses](#fixed-addresses).
   - Connect the USB cable from the PC to J1. It powers the board and carries the console. Leave the other jumpers as delivered; J40 must be on 5-6 for power from J1.
2. **Build the programs of the PC,** in the folder of the library:

   ```sh
   cmake -S . -B build
   cmake --build build
   ```

3. **Open the console** at 115200 baud, 8 data bits, no parity, 1 stop bit. On Linux, the port is `/dev/ttyACM*`; on Ubuntu, you may need `sudo usermod -aG dialout $USER` first and a new login. `screen` writes what it shows to the file `screenlog.0`; Ctrl-A, then K ends it:

   ```sh
   ls /dev/cu.usbmodem*
   screen -L /dev/cu.usbmodem<number> 115200
   ```

   The J-Link can add a port of its own. The right one is still there when the J-Link is unplugged from the PC. If nothing arrives later, check that the jumpers J11 and J13 are on.
4. **Save what is in the flash of the board, if you need it.** The next step overwrites it. See [Save the flash](#save-the-flash).
5. **Build the server for the board and flash it:**

   ```sh
   cmake -G Ninja -S examples/tcp_server/zephyr -B build-board-server \
         -DBOARD=mimxrt1060_evk@B/mimxrt1062/qspi -DZEPHYR_EXTRA_MODULES="$PWD" \
         -DCONFIG_BUILD_OUTPUT_HEX=y
   cmake --build build-board-server
   ```

   Then flash it as [Flash with J-Link](#flash-with-j-link) says, and press SW7, the power-on reset button.
6. **Find the address** on the console. Within about 30 s, these two texts appear, among others:

   ```text
   net_config: IPv4 address: <address of the board>
   listening on 0.0.0.0 port 502
   ```

   Without the first one, the board has no address: check the cable and DHCP. The board makes up a new MAC address at each reset, so **its IP address can change with each reset**.
7. **Set the names** in each terminal of the PC:

   ```sh
   BOARD_IP=<address of the board>
   C=build/examples/omnimodbus_tcp_client
   ```

   `ping $BOARD_IP` must get answers before you go on.

#### Windows with WSL 2

WSL 2 is the Windows Subsystem for Linux. **Nothing in this section was tried with this library.** Build and run the programs of the PC in WSL 2. Build for the board and flash in the [development container](build.md#development-container), which has [J-Link](build.md#j-link), so WSL 2 itself needs no J-Link software. Install Docker Engine inside WSL 2 (the way through Docker Desktop is not verified), and keep the folder of the library in the file system of WSL, not under `/mnt/c`.

Set up in this order:

1. **Network,** before anything else. A program on the PC can reach the board with the default network of WSL 2, which is enough for E1 to E6. For [E7](#e7-the-board-writes-and-reads), the board must reach the PC: use [mirrored networking](https://learn.microsoft.com/en-us/windows/wsl/networking#mirrored-mode-networking) (Windows 11 22H2 or later). Put `networkingMode=mirrored` under `[wsl2]` in the file `.wslconfig` in your Windows user folder, and run `wsl --shutdown`, which ends all WSL terminals and containers. Then allow the port in PowerShell, as administrator, and ask your IT department first on a company PC:

   ```powershell
   New-NetFirewallHyperVRule -Name "omnimodbus" -DisplayName "omnimodbus" -Direction Inbound -VMCreatorId '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -Protocol TCP -LocalPorts 1502
   ```

   After the test, remove the rule with `Remove-NetFirewallHyperVRule -Name "omnimodbus"` (not verified). If you cannot do all this, mark E7 and E8 "not run".
2. **USB:** WSL 2 sees a USB device only after [usbipd-win](https://learn.microsoft.com/en-us/windows/wsl/connect-usb) passes it on. Do it for the J-Link, as [J-Link](build.md#j-link) says.
3. **Console:** open the COM port of the board on Windows with a terminal program, at 115200 baud, and save its output in place of `screenlog.0`.

**The address of the PC** is that of the Windows network adapter in the network of the board (`ipconfig`), not of `vEthernet (WSL)`. For [fixed addresses](#fixed-addresses), set 192.0.2.2 there. **Run the server of E7 in WSL 2,** not in the container: the container passes no port on.

**If the J-Link does not work from WSL 2** (SEGGER says that [WSL does not fully support USB devices](https://kb.segger.com/WSL)), install SEGGER's software on Windows and give the probe back with `usbipd detach --busid <busid>`. Copy `zephyr.hex` and `flash.jlink` into one Windows folder, and change the first line of `flash.jlink` to `loadfile zephyr.hex`. In PowerShell, in that folder, run this; the folder of J-Link may have another name:

```powershell
& "C:\Program Files\SEGGER\JLink\JLink.exe" -device MIMXRT1062xxx6A -if SWD -speed 4000 -autoconnect 1 -NoGui 1 -ExitOnError 1 -CommandFile flash.jlink
$LASTEXITCODE   # must be 0
```

To [save the flash](#save-the-flash) in this way, use `save.jlink` as the command file, and first check yourself that the folder has no `board-flash.bin`. Then check the size and the first four bytes of the file as that section says, in WSL 2 under `/mnt/c`.

#### Flash with J-Link

**These steps were not tried.** The commands follow SEGGER's description of [J-Link Commander](https://kb.segger.com/J-Link_Commander), and the device name is the one that Zephyr uses for this board.

**Flashing overwrites the start of the board's flash, and with it the program that is there.**

1. Write the commands for J-Link into a file. This one is for the server; for the client, use `build-board-client`:

   ```sh
   cat > build/flash.jlink <<'EOF'
   loadfile build-board-server/zephyr/zephyr.hex
   r
   g
   exit
   EOF
   ```

   `loadfile` resets the processor, writes the image and compares it. `r` and `g` reset the processor and start the program.
2. Run them, in the folder of the library:

   ```sh
   JLinkExe -device MIMXRT1062xxx6A -if SWD -speed 4000 -autoconnect 1 \
            -NoGui 1 -ExitOnError 1 -CommandFile build/flash.jlink
   echo $?
   ```

   The last line must be `0`.

The file `zephyr.hex` holds its own addresses. They start at 0x60000000, where the processor sees the QSPI flash, which this board starts from as delivered. To check a build, look at its first lines:

```sh
head -2 build-board-server/zephyr/zephyr.hex
```

The first line must be `:0200000460009A`, which sets the upper half of the address to 0x6000. The second must start with `:10000000`, which is 16 bytes at the lower half 0x0000.

If J-Link cannot connect:

- Try a lower speed: `-speed 400`, then `-speed 100`.
- Check that J9 and J10 are open and that the board has power.
- The program in the flash may be the cause. Set the switches SW4 to ON-OFF-ON-OFF, without an SD card in the board, press SW7, and flash again. Then set SW4 back to OFF-OFF-ON-OFF and press SW7. This is Zephyr's advice, with the names of the EVKB.

To use the debug probe on the board again, put J9 and J10 back.

#### Save the flash

This reads the whole flash, 8 MB, into a file. It was not tried either:

```sh
test ! -e board-flash.bin || echo "STOP: board-flash.bin exists; do not overwrite it"
cat > build/save.jlink <<'EOF'
savebin board-flash.bin 0x60000000 0x800000
exit
EOF
JLinkExe -device MIMXRT1062xxx6A -if SWD -speed 4000 -autoconnect 1 \
         -NoGui 1 -ExitOnError 1 -CommandFile build/save.jlink
echo $?
ls -l board-flash.bin
head -c 4 board-flash.bin; echo
```

The exit code must be `0`, and the file must have 8388608 bytes. Keep a copy elsewhere, and do not save again after flashing: that would overwrite the only copy of the earlier content. If the board started from this flash before, the last command prints `FCFB`, the mark at the start of a flash that the processor can start from. **If it prints something else, do not flash before you know why.** To write the file back, use `loadfile board-flash.bin 0x60000000` in place of the first line of `flash.jlink`.

#### Fixed addresses

Without DHCP, for example with a cable from the board straight to the PC, give the PC's Ethernet port the address 192.0.2.2 with the netmask 255.255.255.0. Add these options to each `cmake` command for the board:

```sh
-DCONFIG_NET_DHCPV4=n '-DCONFIG_NET_CONFIG_MY_IPV4_ADDR="192.0.2.1"'
```

`BOARD_IP` is then 192.0.2.1, also after a reset; the server still prints `listening on 0.0.0.0 port 502`. The address of the PC in [E7](#e7-the-board-writes-and-reads) is 192.0.2.2. On an existing network, take a free address of that network instead.

### A2. The board as server

"Simulator" below means that the expected output is from a run of the same example in Zephyr's simulator, which uses the network of the PC and not Zephyr's own. The commands also ran on a Mac against the example server for Linux.

#### E1 First exchange

```sh
$C -a 10 -n 4 $BOARD_IP 11 22 33
$C -a 100 $BOARD_IP
```

- **Expected** (simulator): `10: 11`, `11: 22`, `12: 33`, `13: 130`, then `exception 2: illegal data address`.

#### E2 One request of each kind

```sh
build/examples/omnimodbus_requests $BOARD_IP 502
```

- **Expected** (simulator), after a reset and E1:

  ```text
  coils 0 to 9: 0 0 0 1 0 1 0 1 0 0
  discrete inputs 0 to 9: 0 0 0 0 0 0 0 0 0 0
  holding registers 20 to 22: 1234 1 2
  holding registers 20 to 20: 466
  holding registers 29 to 32: 290 5 6 320
  input registers 0 to 3: 0 10 20 30
  server ID: exception 1: illegal function
  function code 43: exception 1: illegal function
  ```

#### E3 Many requests

Each run opens a connection, writes 100 registers and reads them back.

```sh
fail=0
time (for i in $(seq 1000); do
  $C -n 100 $BOARD_IP $(seq 1 100) >/dev/null || fail=$((fail+1))
done; echo "$fail of 1000 failed")
```

- **Expected** (simulator): `0 of 1000 failed`. **Record:** the count, each different error text, and the time.

#### E4 A second client

Start this in one terminal. It keeps one connection and reads once a second, 60 times:

```sh
build/examples/omnimodbus_monitor $BOARD_IP 502 60
```

Meanwhile, run E3 again in another terminal.

- **Expected:** 60 times `0.0 degrees, motor off`, and `0 of 1000 failed`. The monitor is made for another server, so its text has no meaning here; it shows that a request succeeded. The two were run together on a Mac only.

#### E5 Silent clients

The example server has four places. A new client gets the place of a silent one only after that one was silent for 60 s. Stop all other clients, then fill the places and try a fifth client:

```sh
for i in 1 2 3 4; do sleep 90 | nc $BOARD_IP 502 & done
sleep 2;  $C $BOARD_IP
sleep 61; $C $BOARD_IP
wait
```

- **Expected** (simulator, with another program in place of `nc`): `connection closed` at first, and a line that starts with `0: ` after the 61 s.
- **Not covered:** the setting `idle_ms`, which closes a silent connection without a new client. The example does not set it.

#### E6 Cable out and in again

```sh
build/examples/omnimodbus_monitor $BOARD_IP 502 0
```

After some lines, pull the network cable from the board. Wait 20 s, and put it back. Ctrl-C ends the monitor.

- **Expected:** errors while the cable is out, for example `time limit passed` or `system error: ...`. After that, `0.0 degrees, motor off` again, without a reset and without a new start of the monitor. In the simulator, a server that was stopped for 4 s gave `time limit passed` twice and then went on. With DHCP, the board gives up its address without the cable and asks for it again afterwards (Zephyr's source). If the console shows another address, start the monitor again with that one, and record it.
- **Record:** the error texts, and the time from the cable to the first good line. Repeat with 3 minutes.

### A3. The board as client

#### E7 The board writes and reads

1. Find the address of the PC: `ipconfig getifaddr en0` on a Mac (`en0` or the port that you use), `hostname -I` on Linux. With WSL 2, see [Windows with WSL 2](#windows-with-wsl-2).
2. Start the server on the PC. If the firewall asks, allow incoming connections:

   ```sh
   build/examples/omnimodbus_tcp_server -p 1502 0.0.0.0
   ```

3. Build the client with the address of the PC, and flash it:

   ```sh
   cmake -G Ninja -S examples/tcp_client/zephyr -B build-board-client \
         -DBOARD=mimxrt1060_evk@B/mimxrt1062/qspi -DZEPHYR_EXTRA_MODULES="$PWD" \
         '-DCONFIG_EXAMPLE_ADDRESS="<address of the PC>"' -DCONFIG_EXAMPLE_PORT=1502 \
         -DCONFIG_EXAMPLE_REGISTER=5 -DCONFIG_EXAMPLE_VALUE=1234 -DCONFIG_EXAMPLE_QUANTITY=3 \
         -DCONFIG_BUILD_OUTPUT_HEX=y
   cmake --build build-board-client
   ```

   Flash it as [Flash with J-Link](#flash-with-j-link) says.

4. Press SW7. The program runs once after each reset. Do it five times.
5. Look at the value on the PC: `$C -p 1502 -a 5 127.0.0.1`

- **Expected** (simulator): on the console `5: 1234`, `6: 60`, `7: 70` after each reset; on the PC `5: 1234`.

#### E8 No server

End the server on the PC with Ctrl-C and press SW7.

- **Expected** (simulator): `system error (errno 111)`, which is "connection refused". A PC whose firewall drops the request gives `time limit passed (errno N)` instead (from the source).

### A4. Record

Copy this table, fill it in, and send it back with `screenlog.0` and the output of the PC. For a failure, add the exact command and its whole output.

Date: ____  Commit: ____  PC and system: ____  Board revision: ____  Zephyr: ____  
J-Link model and software version: ____  Network: router, switch or direct cable: ____  DHCP: yes / no

| Test | Result: pass, fail, not run | Measured values, notes |
|---|---|---|
| E1 first exchange | | |
| E2 each kind | | |
| E3 many requests | | failed: __ of 1000, time: __ |
| E4 second client | | failed: __ of 1000, monitor errors: __ |
| E5 silent clients | | |
| E6 cable | | back after __ s (20 s out), __ s (3 min out) |
| E7 board as client | | good: __ of 5 |
| E8 no server | | |

## Part B. Serial line and RS-485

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

The console must be on another UART. See [Use OmniModbus on Zephyr](zephyr.md#serial-line).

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
- Long fuzzing, which is also open before 1.0, needs no hardware.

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
