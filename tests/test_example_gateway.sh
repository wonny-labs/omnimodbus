#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs the gateway example between TCP clients and the RTU slave example, on 127.0.0.1 and a free
# port, and on the serial line that the pair program makes of pseudo terminals. A pseudo terminal of
# Linux has no parity, so the calls have -P none.
# Usage: test_example_gateway.sh <pair program> <slave example> <gateway example>
#                                <TCP client example> <test client>
pair=$1
slave=$2
gateway=$3
client=$4
test_client=$5
failures=0
output=$(mktemp) || exit 1
gateway_output=$(mktemp) || exit 1
pair_pid=
slave_pid=
gateway_pid=

stop() {
	for pid in $gateway_pid $slave_pid $pair_pid; do
		{ kill "$pid" && wait "$pid"; } 2>/dev/null
	done
	rm -f "$output" "$gateway_output"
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

# await <what> <sed expression> <file>: waits for a line of the file and sets found to what the
# expression prints
await() {
	found=
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		found=$(sed -n "$2" "$3")
		[ -z "$found" ] || return
		sleep 1
	done
	echo "FAILED $1:"
	cat "$3"
	exit 1
}

# ask <what> <expected exit code> <expected output> <argument of the client>...
ask() {
	what=$1
	expected_code=$2
	expected=$3
	shift 3
	out=$("$client" -p "$port" "$@" 2>&1)
	check "$what" "$expected_code" "$expected" $? "$out"
}

"$pair" >"$output" 2>&1 &
pair_pid=$!
await "the pair makes no line" 's/^serial line between \([^ ]*\) and \([^ ]*\);.*/\1 \2/p' "$output"
a=${found% *}
b=${found#* }
"$slave" -P none -b 38400 -s 2 "$a" >"$output" 2>&1 &
slave_pid=$!
await "the slave does not start" 's/^unit \([0-9]*\) on .*/\1/p' "$output"
"$gateway" -p 0 -P none -b 38400 -s 2 127.0.0.1 "$b" >"$gateway_output" 2>&1 &
gateway_pid=$!
await "the gateway does not listen" 's/^listening on 127\.0\.0\.1 port \([0-9]*\);.*/\1/p' \
	"$gateway_output"
port=$found
# A slave drops what comes before the line was quiet for a while.
sleep 1

ask "a client reads the slave" 0 "3: 30
4: 40" -u 1 -a 3 -n 2 127.0.0.1
ask "a client writes values and reads them back" 0 "10: 11
11: 22
12: 33" -u 1 -a 10 127.0.0.1 11 22 33
ask "an exception of the slave comes through" 1 "exception 2: illegal data address" \
	-u 1 -a 100 127.0.0.1
ask "a unit that does not answer" 1 "exception 11: gateway target device failed to respond" \
	-u 2 127.0.0.1
ask "a unit that cannot be on the line" 1 "exception 10: gateway path unavailable" \
	-u 255 127.0.0.1
ask "the slave still answers" 0 "11: 22" -u 1 -a 11 127.0.0.1

"$test_client" "$port"
check "the other requests" 0 "" $? ""

{ kill "$pair_pid" && wait "$pair_pid"; } 2>/dev/null
pair_pid=
ask "a request when the port is gone" 1 "exception 11: gateway target device failed to respond" \
	-u 1 127.0.0.1
for _ in 1 2 3 4 5; do
	kill -0 "$gateway_pid" 2>/dev/null || break
	sleep 1
done
# Ends a gateway that still runs; its exit code is then not 1.
kill "$gateway_pid" 2>/dev/null
wait "$gateway_pid" 2>/dev/null
code=$?
gateway_pid=
out=$(tail -n 1 "$gateway_output")
case $out in "$b: "?*) out=reason ;; esac
check "the gateway then ends, and says why" 1 reason $code "$out"

out=$("$gateway" -p 0 127.0.0.1 /dev/omnimodbus-none 2>&1)
code=$?
case $out in "/dev/omnimodbus-none: "?*) out=reason ;; esac
check "says why the port does not open" 1 reason $code "$out"

for arguments in "" "127.0.0.1" "x" "localhost x" "127.0.0.1 x y" "-p 65536 127.0.0.1 x" \
	"-p x 127.0.0.1 x" "-b 0 127.0.0.1 x" "-b 1x 127.0.0.1 x" "-P x 127.0.0.1 x" \
	"-s 3 127.0.0.1 x" "-x 127.0.0.1 x"; do
	# Unquoted on purpose: one word for each argument.
	out=$("$gateway" $arguments 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "refuses the arguments '$arguments'" 2 usage $code "$out"
done

[ "$failures" -eq 0 ]
