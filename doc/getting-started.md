# Getting started with OmniModbus

For a developer who wants to see the library work before writing a program. This page runs the examples and the tests, on Linux and on Zephyr. The [user guide](user-guide.md) shows how to write your own program.

All commands run in the folder of the library. First build it for Linux, as in the [quick start](../README.md#quick-start-on-linux); the programs are then in `build/`.

## TCP on Linux

The quick start runs the server and the client. More about the two:

- **The server** has 100 values in each table: coils, discrete inputs, holding registers and input registers. It listens only on the address that you give. With `127.0.0.1`, only programs on the same computer reach it. In WSL 2, run both programs inside WSL.
- **The client** writes the values, if you give any, and then reads. Without values, it only reads.
- **A real device:** give its address and leave out `-p`; the port is then 502. **Values change the registers of the device.**

Without an argument, each example prints its options.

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

`omnimodbus_pty_pair` also delays the bytes as a real line does. Other programs that join two pseudo terminals, such as `socat`, do not. The slave then answers sooner than any real slave could, and the master drops the reply. `-b 115200` for both is enough for short requests, but not for long ones.

## A real serial port

This version was tested on pseudo terminals only, not yet with real serial ports or RS-485.

- **Port:** for example `/dev/ttyUSB0`. A user often needs a right for it; on Ubuntu, the group `dialout` has it.
- **Settings of the line:** `-b` for the baud rate, `-P` for the parity and `-s` for the stop bits. They must be those of the device. The defaults are 19200 baud, even parity and 1 stop bit.
- **Unit:** `-u`.
- **WSL 2** has no `/dev/ttyUSB0` until the USB adapter is passed through from Windows to WSL (not verified).

## Zephyr

You need Linux and a Zephyr environment in which Zephyr's own examples build, with `ZEPHYR_BASE` set. **TCP needs Zephyr 4.4 or later.** It is tested with 4.5.0.

The [quick start](../README.md#quick-start-on-zephyr) runs the server on Zephyr. For the other direction, start the server for Linux:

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

**For a board with Ethernet** (not tried yet):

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

## Run the tests

After the build from the quick start:

```sh
ctest --test-dir build --output-on-failure
```

The tests use the network only on `127.0.0.1` and `::1`, and pseudo terminals in place of serial ports. Their names start with `omnimodbus.`. With a C++ compiler, they also check that every header works in C++.

**Everything on Linux with one command.** This script builds with and without optimisation and runs all tests and examples. It needs no root, installs nothing and builds in `build-linux/`. At the end it says `All tests passed.`; after a failure, it names the step and returns an error:

```sh
sh scripts/test-linux.sh
```

With `-s`, it also looks for memory errors and undefined behaviour, and builds in `build-linux-sanitizers/`. Without the script, use `-DOMNIMODBUS_SANITIZERS=address,undefined` for CMake. If AddressSanitizer does not work on your computer, use `undefined` alone.

**On GitHub.** Three workflows test the library on Linux; none tests Zephyr:

| Workflow | Runs | What |
|---|---|---|
| `ci.yml` | For every push and pull request | This script on Ubuntu 24.04 with GCC and with Clang, each without and with `-s`, with libmodbus and pymodbus installed; the tests with threads under ThreadSanitizer |
| `platforms.yml` | For every push to `main`, and by hand | This script on x86-64 with musl; a debug build and its tests on 32-bit Arm with musl and with glibc, in an emulator |
| `fuzz.yml` | By hand, before a release | Each fuzz target for one hour. If one finds something, the job keeps the input as an artifact |

**Threads.** With `-DOMNIMODBUS_SANITIZERS=thread` for CMake, the test `omnimodbus.threads` finds data that several clients or servers share by mistake.

**Against libmodbus.** The tests can also run each role against libmodbus, another Modbus library. On Ubuntu or Debian, install it and configure again. For a copy in an unusual place, add `-DCMAKE_PREFIX_PATH=<its folder>` to the second command:

```sh
sudo apt install libmodbus-dev
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure -R libmodbus
```

Only these test programs link libmodbus, which is under the LGPL. The OmniModbus library itself does not.

**Against pymodbus.** These tests cover function codes for which libmodbus has no call: 8 (return the data) and 43/14 (device identification), with your own function on the server and a raw request on the client. Install the pinned version in a virtual environment and configure in a new folder, while the environment is active:

```sh
python3 -m venv build-venv
. build-venv/bin/activate
pip install --require-hashes --only-binary :all: -r tests/interop/pymodbus-requirements.txt
cmake -S . -B build-pymodbus
cmake --build build-pymodbus
ctest --test-dir build-pymodbus --output-on-failure -R pymodbus
```

**Fuzzing.** The normal test run gives each fuzz target a fixed row of random inputs. For real fuzzing, build with libFuzzer, which needs Clang on Linux, and start a target. All their names start with `omnimodbus_fuzz_`:

```sh
cmake -S . -B build-fuzz -DCMAKE_C_COMPILER=clang -DOMNIMODBUS_LIBFUZZER=ON \
      -DOMNIMODBUS_SANITIZERS=address,undefined
cmake --build build-fuzz
build-fuzz/tests/omnimodbus_fuzz_tcp_client -max_total_time=60
```

To repeat a finding, give the target the saved file as its only argument. A normal build can do this too.

**Zephyr.** On Linux, in a Zephyr environment:

```sh
sh scripts/test-zephyr.sh
```

It tests TCP on Zephyr's own network, and the serial line, in the simulator and on an emulated Arm Cortex-M3. It also runs the examples for Zephyr and Linux against each other. With `--quick`, it leaves most of the emulated part out. The tests and examples also have the files that twister, Zephyr's test runner, needs.
