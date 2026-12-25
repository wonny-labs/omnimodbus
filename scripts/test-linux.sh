#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Builds the library on Linux, also in WSL 2, runs all tests, and then shows the client example
# against a small test server on 127.0.0.1. Needs a C compiler, make and CMake 3.20 or later. It
# installs nothing, needs no root, and writes only into the build folder.
#
# Usage: sh scripts/test-linux.sh [-s] [build folder]
#   -s   also find memory errors and undefined behaviour (AddressSanitizer, UBSan)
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

title "configuring $build"
cmake -S "$root" -B "$build" -G "Unix Makefiles" -DOMNIMODBUS_BUILD_TESTS=ON \
	-DOMNIMODBUS_BUILD_EXAMPLES=ON -DOMNIMODBUS_SANITIZERS="$sanitizers"

title "building"
cmake --build "$build" --parallel "$jobs"

title "running the tests"
(cd "$build" && ctest --output-on-failure --parallel "$jobs")

title "running the client example"
server=$build/tests/omnimodbus_tcp_peer
client=$build/examples/omnimodbus_tcp_client
echo "It writes 11, 22 and 33 to the holding registers 10 to 12 and reads them back:"
echo "$server $client -p '{port}' -a 10 127.0.0.1 11 22 33"
out=$("$server" "$client" -p '{port}' -a 10 127.0.0.1 11 22 33)
echo "$out"
[ "$out" = "10: 11
11: 22
12: 33" ]

echo
echo "All tests passed."
echo "To try it by hand, start the server in one terminal and the client in another:"
echo "  $server -p 1502"
echo "  $client -p 1502 -a 10 127.0.0.1 11 22 33"
