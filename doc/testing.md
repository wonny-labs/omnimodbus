# Test OmniModbus

For a developer who changes the library, or wants to see its tests pass on their own system. The [development container](build.md#development-container) has all tools for this page except Clang.

## On Linux

After the build from the [quick start](../README.md#quick-start-on-linux):

```sh
ctest --test-dir build --output-on-failure
```

The tests use the network only on `127.0.0.1` and `::1`, and pseudo terminals in place of serial ports. Their names start with `omnimodbus.`. With a C++ compiler, they also check that every header works in C++.

### Everything with one command

This script builds with and without optimisation and runs all tests and examples. It needs no root, installs nothing and builds in `build-linux/`. At the end it says `All tests passed.`; after a failure, it names the step and returns an error:

```sh
sh scripts/test-linux.sh
```

With `-s`, it also looks for memory errors and undefined behaviour, and builds in `build-linux-sanitizers/`. Without the script, use `-DOMNIMODBUS_SANITIZERS=address,undefined` for CMake. If AddressSanitizer does not work on your computer, use `undefined` alone.

### Threads

With `-DOMNIMODBUS_SANITIZERS=thread` for CMake, the test `omnimodbus.threads` finds data that several clients or servers share by mistake.

## On GitHub

Five workflows test the library. None uses a real device:

| Workflow | Runs | What |
|---|---|---|
| `ci.yml` | For every push and pull request | `scripts/test-linux.sh` on Ubuntu 24.04 with GCC and with Clang, each without and with `-s`, with libmodbus and pymodbus installed; all tests as strict C99 and as C17, with GCC; the tests with a shared library; the tests with threads under ThreadSanitizer |
| `platforms.yml` | For every push to `main`, and by hand | The same script on x86-64 with musl; a debug build and its tests on 32-bit Arm with musl and with glibc, in an emulator, without `omnimodbus.build_options` because of its time |
| `zephyr.yml` | For every push and pull request | `scripts/test-zephyr.sh` with the Zephyr version in [`zephyr-west.yml`](../.github/zephyr-west.yml), see [On Zephyr](#on-zephyr) |
| `devcontainer.yml` | When the [development container](build.md#development-container) changes, and by hand | Builds the container on x86-64 and on 64-bit Arm, runs both scripts in it, and builds the Zephyr examples for the MIMXRT1060-EVKB, all without J-Link |
| `fuzz.yml` | Every week, and by hand before a release | Each fuzz target for 10 minutes every week, or for one hour by hand. If one finds something, the job keeps the input as an artifact |

## Against libmodbus

The tests can also run each role against libmodbus, another Modbus library. On Ubuntu or Debian, install it and configure again. For a copy in an unusual place, add `-DCMAKE_PREFIX_PATH=<its folder>` to the second command:

```sh
sudo apt install libmodbus-dev
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure -R libmodbus
```

Only these test programs link libmodbus, which is under the LGPL. The OmniModbus library itself does not.

## Against pymodbus

These tests cover function codes for which libmodbus has no call: 8 (return the data) and 43/14 (device identification), with your own function on the server and a raw request on the client. Install the pinned version in a virtual environment and configure in a new folder, while the environment is active:

```sh
python3 -m venv build-venv
. build-venv/bin/activate
pip install --require-hashes --only-binary :all: -r tests/interop/pymodbus-requirements.txt
cmake -S . -B build-pymodbus
cmake --build build-pymodbus
ctest --test-dir build-pymodbus --output-on-failure -R pymodbus
```

## Fuzzing

The normal test run gives each fuzz target a fixed row of random inputs. For real fuzzing, build with libFuzzer, which needs Clang on Linux, and start a target. All their names start with `omnimodbus_fuzz_`:

```sh
cmake -S . -B build-fuzz -DCMAKE_C_COMPILER=clang -DOMNIMODBUS_LIBFUZZER=ON \
      -DOMNIMODBUS_SANITIZERS=address,undefined
cmake --build build-fuzz
build-fuzz/tests/omnimodbus_fuzz_tcp_client -max_total_time=60
```

To repeat a finding, give the target the saved file as its only argument. A normal build can do this too.

## On Zephyr

On Linux, in a Zephyr environment:

```sh
sh scripts/test-zephyr.sh
```

It tests TCP on Zephyr's own network, and the serial line, in the simulator and on an emulated Arm Cortex-M3. It also runs the examples for Zephyr and Linux against each other. With `--quick`, it leaves most of the emulated part out. The tests and examples also have the files that twister, Zephyr's test runner, needs.
