#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs the TCP server example on 127.0.0.1 with a free port, and the TCP client example against it.
# Shows each command and what it prints, and compares the output.
# Usage: test_example_tcp_server.sh <server example> <client example>
server=$1
client=$2
failures=0
output=$(mktemp) || exit 1
pid=

stop() {
	[ -z "$pid" ] || { kill "$pid" && wait "$pid"; } 2>/dev/null
	rm -f "$output"
}
trap stop EXIT
trap 'exit 1' HUP INT TERM

# check <what> <expected exit code> <expected output> <actual exit code> <actual output>
check() {
	if [ "$2" -eq "$4" ] && [ "$3" = "$5" ]; then
		echo "ok     $1"
	else
		echo "FAILED $1: exit code $4, expected $2; output:"
		echo "$5"
		echo "expected:"
		echo "$3"
		failures=$((failures + 1))
	fi
}

# ask <what> <expected exit code> <expected output> <argument of the client>...
ask() {
	what=$1
	expected_code=$2
	expected=$3
	shift 3
	echo "\$ $client $*"
	out=$("$client" "$@" 2>&1)
	code=$?
	echo "$out"
	check "$what" "$expected_code" "$expected" $code "$out"
}

echo "\$ $server -p 0 127.0.0.1"
"$server" -p 0 127.0.0.1 >"$output" 2>&1 &
pid=$!
port=
for _ in 1 2 3 4 5 6 7 8 9 10; do
	port=$(sed -n 's/^listening on 127\.0\.0\.1 port \([0-9]*\);.*/\1/p' "$output")
	[ -z "$port" ] || break
	sleep 1
done
cat "$output"
if [ -z "$port" ]; then
	echo "FAILED the server does not listen"
	exit 1
fi

ask "the client reads the first values of the server" 0 "3: 30
4: 40" -p "$port" -a 3 -n 2 127.0.0.1
ask "the client writes values and reads them back" 0 "10: 11
11: 22
12: 33" -p "$port" -a 10 127.0.0.1 11 22 33
ask "a new connection sees the values, for every unit" 0 "9: 90
10: 11
11: 22
12: 33
13: 130" -p "$port" -a 9 -n 5 -u 1 127.0.0.1
ask "an address that the server does not have" 1 "exception 2: illegal data address" \
	-p "$port" -a 100 127.0.0.1

out=$("$server" -p "$port" 127.0.0.1 2>&1)
code=$?
case $out in "system error: "?*) out=reason ;; esac
check "a second server on the same port says why it ends" 1 reason $code "$out"

for arguments in "" "-p 0" "-p 65536 127.0.0.1" "-p x 127.0.0.1" "-p -1 127.0.0.1" \
	"-x 127.0.0.1" "-p 0 127.0.0.1 ::1" "-p 0 localhost"; do
	# Unquoted on purpose: one word for each argument.
	out=$("$server" $arguments 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "the server refuses the arguments '$arguments'" 2 usage $code "$out"
done

kill -0 "$pid" 2>/dev/null
check "the server still runs" 0 "" $? ""

[ "$failures" -eq 0 ]
