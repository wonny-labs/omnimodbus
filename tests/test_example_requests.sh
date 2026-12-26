#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs the example with one request of each kind against the TCP server example, on 127.0.0.1 and a
# free port, and compares what it prints.
# Usage: test_example_requests.sh <server example> <example>
server=$1
example=$2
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

out=$("$example" 127.0.0.1 "$port" 2>&1)
check "sends one request of each kind" 0 "coils 0 to 9: 0 0 0 1 0 1 0 1 0 0
discrete inputs 0 to 9: 0 0 0 0 0 0 0 0 0 0
holding registers 20 to 22: 1234 1 2
holding registers 20 to 20: 466
holding registers 29 to 32: 290 5 6 320
input registers 0 to 3: 0 10 20 30
server ID: exception 1: illegal function
function code 43: exception 1: illegal function" $? "$out"

# Nobody listens on port 1.
out=$("$example" 127.0.0.1 1 2>&1)
code=$?
case $out in "system error: "?*) out=reason ;; esac
check "shows why there is no connection" 1 reason $code "$out"

for arguments in "" "127.0.0.1" "127.0.0.1 0" "127.0.0.1 65536" "127.0.0.1 1x" "127.0.0.1 -1" \
	"127.0.0.1 1 2"; do
	# Unquoted on purpose: one word for each argument.
	out=$("$example" $arguments 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "refuses the arguments '$arguments'" 2 usage $code "$out"
done

[ "$failures" -eq 0 ]
