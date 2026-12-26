#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs the RTU slave example and the RTU master example on the two ends of a serial line that the
# pair program makes of pseudo terminals. Shows each command and what it prints, and compares the
# output. A pseudo terminal of Linux has no parity, so the calls have -P none.
# Usage: test_example_rtu_slave.sh <pair program> <slave example> <master example>
pair=$1
slave=$2
master=$3
failures=0
output=$(mktemp) || exit 1
pair_pid=
slave_pid=

stop() {
	for pid in $slave_pid $pair_pid; do
		{ kill "$pid" && wait "$pid"; } 2>/dev/null
	done
	slave_pid=
	pair_pid=
}
trap 'stop; rm -f "$output"' EXIT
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

# await <what> <sed expression>: waits for a line of the output and prints what the expression finds
await() {
	found=
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		found=$(sed -n "$2" "$output")
		[ -z "$found" ] || break
		sleep 1
	done
	cat "$output"
	if [ -z "$found" ]; then
		echo "FAILED $1"
		exit 1
	fi
}

# start <options of the pair, or ""> <option of the slave>...: sets a and b, the ends of the line
start() {
	options=$1
	shift
	echo "\$ $pair $options"
	# Unquoted on purpose: no argument if it is empty.
	"$pair" $options >"$output" 2>&1 &
	pair_pid=$!
	await "the pair makes no line" 's/^serial line between \([^ ]*\) and \([^ ]*\);.*/\1 \2/p'
	a=${found% *}
	b=${found#* }
	echo "\$ $slave $* $a"
	"$slave" "$@" "$a" >"$output" 2>&1 &
	slave_pid=$!
	await "the slave does not start" 's/^unit \([0-9]*\) on .*/\1/p'
	# A slave drops what comes before the line was quiet for a while, because it can have opened the
	# port inside a frame.
	sleep 1
}

# ask <what> <expected exit code> <expected output> <argument of the master>...
ask() {
	what=$1
	expected_code=$2
	expected=$3
	shift 3
	echo "\$ $master $*"
	out=$("$master" "$@" 2>&1)
	code=$?
	echo "$out"
	check "$what" "$expected_code" "$expected" $code "$out"
}

start "" -P none
ask "the master reads the first values of the slave" 0 "3: 30
4: 40" -P none -a 3 -n 2 "$b"
ask "the master writes values and reads them back" 0 "10: 11
11: 22
12: 33" -P none -a 10 "$b" 11 22 33
ask "the slave keeps the values" 0 "9: 90
10: 11
11: 22
12: 33
13: 130" -P none -a 9 -n 5 "$b"
ask "a long request and a long reply" 0 "$(i=0; while [ $i -lt 100 ]; do echo "$i: 7"; i=$((i + 1)); done)" \
	-P none "$b" $(i=0; while [ $i -lt 100 ]; do echo 7; i=$((i + 1)); done)
ask "an address that the slave does not have" 1 "exception 2: illegal data address" \
	-P none -a 100 "$b"
ask "another unit gets no answer" 1 "time limit passed" -P none -u 2 "$b"
ask "the slave still answers" 0 "10: 7" -P none -a 10 "$b"

kill "$pair_pid" && wait "$pair_pid" 2>/dev/null
pair_pid=
for _ in 1 2 3 4 5 6 7 8 9 10; do
	kill -0 "$slave_pid" 2>/dev/null || break
	sleep 1
done
# Ends a slave that still runs; its exit code is then not 1.
kill "$slave_pid" 2>/dev/null
wait "$slave_pid" 2>/dev/null
code=$?
slave_pid=
out=$(tail -n 1 "$output")
case $out in "system error: "?*) out=reason ;; esac
check "the slave ends when the port is gone, and says why" 1 reason $code "$out"

start -e -P none -e -b 115200 -s 2 -u 17
ask "a line that returns the sent bytes" 0 "10: 5" -P none -e -b 115200 -s 2 -u 17 -a 10 "$b" 5
ask "and once more" 0 "10: 6
11: 7" -P none -e -b 115200 -s 2 -u 17 -a 10 "$b" 6 7
stop

out=$("$slave" /dev/omnimodbus-none 2>&1)
code=$?
case $out in "system error: "?*) out=reason ;; esac
check "the slave says why the port does not open" 1 reason $code "$out"

for arguments in "" "-b 0 x" "-b 1x x" "-P x x" "-s 0 x" "-s 3 x" "-u 0 x" "-u 248 x" "-x x" "x y"; do
	# Unquoted on purpose: one word for each argument.
	out=$("$slave" $arguments 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "the slave refuses the arguments '$arguments'" 2 usage $code "$out"
done

[ "$failures" -eq 0 ]
