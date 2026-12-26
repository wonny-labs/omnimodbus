#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Builds the library on Linux and runs all tests, first without and then with optimisation, because a
# compiler finds other faults then. After that it runs the server example and the client example
# against it, on 127.0.0.1 and a free port, and the examples of a serial slave and a serial master on
# two pseudo terminals, so it needs no serial port. It should also work in WSL 2, but is not tested
# there yet. Needs a C compiler, make and CMake 3.20 or later. It installs nothing, needs no root, and
# writes only into the build folder, apart from temporary files, which it removes. It ends the programs
# that it started.
#
# Usage: sh scripts/test-linux.sh [-s] [build folder]
#   -s   without optimisation, also find memory errors and undefined behaviour (AddressSanitizer,
#        UBSan)
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
sanitizers=
if [ "${1:-}" = "-s" ]; then
	sanitizers=address,undefined
	shift
fi
build=${1:-$root/build-linux${sanitizers:+-sanitizers}}

step="checking the tools"
trap 'code=$?; [ "$code" -eq 0 ] || { echo; echo "FAILED while $step (exit code $code)."; }' EXIT

title() {
	step=$1
	echo
	echo "== $1"
}

title "checking the tools"
for tool in cmake make "${CC:-cc}"; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "$tool is missing. On Ubuntu and Debian: sudo apt install build-essential cmake"
		exit 1
	fi
done
cmake --version | head -n 1
"${CC:-cc}" --version | head -n 1

jobs=$(getconf _NPROCESSORS_ONLN)

# build_and_test <build type> <sanitizers>, in a folder of its own for each build type
build_and_test() {
	title "$1${2:+ with sanitizers}: configuring $build/$1"
	cmake -S "$root" -B "$build/$1" -G "Unix Makefiles" -DCMAKE_BUILD_TYPE="$1" \
		-DOMNIMODBUS_BUILD_TESTS=ON -DOMNIMODBUS_BUILD_EXAMPLES=ON \
		-DOMNIMODBUS_SANITIZERS="$2"
	title "$1: building"
	cmake --build "$build/$1" --parallel "$jobs"
	title "$1: running the tests"
	(cd "$build/$1" && ctest --output-on-failure --parallel "$jobs")
}
build_and_test Debug "$sanitizers"
build_and_test Release ""

title "running the client example against the server example"
server=$build/Release/examples/omnimodbus_tcp_server
client=$build/Release/examples/omnimodbus_tcp_client
sh "$root/tests/test_example_tcp_server.sh" "$server" "$client"

title "running the example of a serial master against the test slave"
peer=$build/Release/tests/omnimodbus_rtu_peer
master=$build/Release/examples/omnimodbus_rtu_master
sh "$root/tests/test_example_rtu_master.sh" "$peer" "$master"

title "running the examples of a serial slave and a serial master against each other"
pair=$build/Release/tests/omnimodbus_pty_pair
slave=$build/Release/examples/omnimodbus_rtu_slave
sh "$root/tests/test_example_rtu_slave.sh" "$pair" "$slave" "$master"

echo
echo "All tests passed."
echo "To try it by hand, start the server in one terminal and the client in another:"
echo "  $server -p 1502 127.0.0.1"
echo "  $client -p 1502 -a 10 127.0.0.1 11 22 33"
echo "And a serial line without a serial port, in three terminals. The first program prints the two"
echo "ends of the line, such as /dev/pts/5 and /dev/pts/6; give one to the slave, one to the master:"
echo "  $pair"
echo "  $slave -P none /dev/pts/5"
echo "  $master -P none -a 10 /dev/pts/6 11 22 33"
echo "A real adapter is a device such as /dev/ttyUSB0. In WSL 2 it must first be passed through from"
echo "Windows to WSL (not verified)."
