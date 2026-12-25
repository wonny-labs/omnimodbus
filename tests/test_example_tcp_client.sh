#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs the TCP client example against the test server and compares what it prints.
# Usage: test_example_tcp_client.sh <test server> <example>
peer=$1
example=$2
failures=0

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

out=$("$peer" "$example" -p '{port}' -a 16 127.0.0.1 11 0x16 65535 2>&1)
check "writes the values and reads them back" 0 "16: 11
17: 22
18: 65535" $? "$out"

out=$("$peer" "$example" -p '{port}' -a 97 -n 3 -u 1 localhost 2>&1)
check "only reads without a value" 0 "97: 970
98: 980
99: 990" $? "$out"

out=$("$peer" "$example" -p '{port}' -a 98 -n 3 127.0.0.1 2>&1)
check "shows an exception of the server" 1 "exception 2: illegal data address" $? "$out"

# The server listens, but the client uses another port: nobody listens on port 1.
out=$("$example" -p 1 127.0.0.1 2>&1)
code=$?
case $out in "system error: "?*) out=reason ;; esac
check "shows why there is no connection" 1 reason $code "$out"

for arguments in "" "-p 0 127.0.0.1" "-p 65536 127.0.0.1" "-n 126 127.0.0.1" "127.0.0.1 65536" \
	"127.0.0.1 1x" "-u 256 127.0.0.1" "-x 127.0.0.1" "-a 65536 127.0.0.1" "127.0.0.1 -1"; do
	# Unquoted on purpose: one word for each argument.
	out=$("$example" $arguments 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "refuses the arguments '$arguments'" 2 usage $code "$out"
done

[ "$failures" -eq 0 ]
