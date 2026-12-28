#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs the example of a client in an event loop against the TCP server example, on 127.0.0.1 and a
# free port. To show that the program works on while it waits for a reply, the server is stopped with
# SIGSTOP: the system still takes the connection and the request, but no reply comes.
# Usage: test_example_event_loop.sh <server example> <example>
server=$1
example=$2
failures=0
output=$(mktemp) || exit 1
input=$(mktemp) || exit 1
pid=

stop() {
	# A stopped process ends only when it goes on.
	[ -z "$pid" ] || { kill "$pid" && kill -CONT "$pid" && wait "$pid"; } 2>/dev/null
	rm -f "$output" "$input"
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

"$server" -p 0 127.0.0.1 >"$output" 2>&1 &
pid=$!
port=
for _ in 1 2 3 4 5 6 7 8 9 10; do
	port=$(sed -n 's/^listening on 127\.0\.0\.1 port \([0-9]*\);.*/\1/p' "$output")
	[ -z "$port" ] || break
	sleep 1
done
if [ -z "$port" ]; then
	echo "FAILED the server does not listen"
	exit 1
fi

start=$(date +%s)
out=$("$example" 127.0.0.1 "$port" 2 </dev/null 2>&1)
check "reads the register twice, also without any input" 0 "register 0: 0
register 0: 0" $? "$out"
[ $(($(date +%s) - start)) -ge 1 ]
check "with a second between the two" 0 "" $? ""

# The input is there from the start, and the reply never comes. So a program that only waits for the
# reply would print the two lines the other way round, however slow the computer is.
echo hello >"$input"
kill -STOP "$pid"
out=$("$example" 127.0.0.1 "$port" 1 <"$input" 2>&1)
check "takes input while a reply is outstanding" 1 "input during a request: hello
time limit passed" $? "$out"
kill -CONT "$pid"

# Nobody listens on port 1.
out=$("$example" 127.0.0.1 1 1 </dev/null 2>&1)
code=$?
case $out in "system error: "?*) out=reason ;; esac
check "shows why there is no connection" 1 reason $code "$out"

for arguments in "" "127.0.0.1 1" "127.0.0.1 0 1" "127.0.0.1 1 x" "127.0.0.1 1 1 1"; do
	# Unquoted on purpose: one word for each argument.
	out=$("$example" $arguments </dev/null 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "refuses the arguments '$arguments'" 2 usage $code "$out"
done

[ "$failures" -eq 0 ]
