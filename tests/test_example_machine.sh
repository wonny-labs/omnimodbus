#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs the example of a server with its own data and event loop, and against it the example that
# reads a device again and again, also while the server is gone for a moment. The TCP client example
# changes the speed of the machine. All on 127.0.0.1 and a free port.
# Usage: test_example_machine.sh <machine example> <monitor example> <client example>
machine=$1
monitor=$2
client=$3
failures=0
output=$(mktemp) || exit 1
readings=$(mktemp) || exit 1
machine_pid=
monitor_pid=

stop() {
	for pid in $machine_pid $monitor_pid; do
		{ kill "$pid" && wait "$pid"; } 2>/dev/null
	done
	rm -f "$output" "$readings"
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

# start_machine <port>: sets port to the one on which it listens
start_machine() {
	"$machine" 127.0.0.1 "$1" >"$output" 2>&1 &
	machine_pid=$!
	port=
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		port=$(sed -n 's/^listening on 127\.0\.0\.1 port \([0-9]*\);.*/\1/p' "$output")
		[ -z "$port" ] || return
		sleep 1
	done
	echo "FAILED the machine does not listen:"
	cat "$output"
	exit 1
}

# await <what> <line number> <pattern>: waits until a line from that number on matches
await() {
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		if tail -n "+$2" "$readings" | grep -q "$3"; then
			echo "ok     $1"
			return
		fi
		sleep 1
	done
	echo "FAILED $1; the monitor printed:"
	cat "$readings"
	failures=$((failures + 1))
}

start_machine 0
out=$("$monitor" 127.0.0.1 "$port" 1 2>&1)
check "the machine stands still at first" 0 "20.0 degrees, motor off" $? "$out"

out=$("$monitor" -v 127.0.0.1 "$port" 1 2>&1)
code=$?
case $out in
*"sent "*" 00 06 ff 04 00 00 00 02"*"received "*" 00 07 ff 04 04 41 a0 00 00"*)
	out=frames ;;
esac
check "-v shows the frames" 0 frames $code "$out"

"$monitor" 127.0.0.1 "$port" 0 >"$readings" 2>&1 &
monitor_pid=$!
await "the monitor reads, and stays connected" 1 "^20\.0 degrees, motor off$"

out=$("$client" -p "$port" 127.0.0.1 1500 2>&1)
check "another client sets the speed" 0 "0: 1500" $? "$out"
await "the monitor sees that the motor runs" 1 ", motor on$"
await "the machine works on between the requests" 1 "^[234][0-9]\.[1-9] degrees, motor on$"

out=$("$client" -p "$port" 127.0.0.1 3001 2>&1)
check "a speed that is too high is refused" 1 "exception 3: illegal data value" $? "$out"
out=$("$client" -p "$port" -a 0 127.0.0.1 7 8 2>&1)
check "so is a write behind the last register" 1 "exception 2: illegal data address" $? "$out"
out=$("$client" -p "$port" 127.0.0.1 2>&1)
check "and nothing of the two is stored" 0 "0: 1500" $? "$out"

{ kill "$machine_pid" && wait "$machine_pid"; } 2>/dev/null
machine_pid=
await "the monitor says that the connection is gone" 1 "^connection closed\|^system error: "
next=$(($(wc -l <"$readings") + 1))
start_machine "$port"
await "the monitor connects again by itself" "$next" "^20\.0 degrees, motor off$"

for arguments in "" "127.0.0.1" "127.0.0.1 65536" "127.0.0.1 x" "localhost 0" "127.0.0.1 0 1"; do
	# Unquoted on purpose: one word for each argument.
	out=$("$machine" $arguments 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "the machine refuses the arguments '$arguments'" 2 usage $code "$out"
done
for arguments in "" "127.0.0.1 1" "127.0.0.1 0 1" "127.0.0.1 1 x" "-x 127.0.0.1 1 1" \
	"127.0.0.1 1 1 1"; do
	out=$("$monitor" $arguments 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "the monitor refuses the arguments '$arguments'" 2 usage $code "$out"
done

[ "$failures" -eq 0 ]
