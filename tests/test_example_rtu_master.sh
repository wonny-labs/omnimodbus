#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Runs the RTU master example against the test slave, on a pseudo terminal, and compares what it
# prints. A pseudo terminal of Linux has no parity, so most calls have -P none.
# Usage: test_example_rtu_master.sh <test slave> <example>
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

out=$("$peer" "$example" -P none -a 16 '{device}' 11 0x16 65535 2>&1)
check "writes the values and reads them back" 0 "16: 11
17: 22
18: 65535" $? "$out"

out=$("$peer" "$example" -P none -b 115200 -s 2 -u 1 -a 97 -n 3 '{device}' 2>&1)
check "only reads without a value" 0 "97: 970
98: 980
99: 990" $? "$out"

out=$("$peer" -e "$example" -P none -e -a 16 '{device}' 7 2>&1)
check "drops the echo of the line" 0 "16: 7" $? "$out"

out=$("$peer" "$example" -P none -a 98 -n 3 '{device}' 2>&1)
check "shows an exception of the slave" 1 "exception 2: illegal data address" $? "$out"

out=$("$peer" "$example" -P none -u 2 '{device}' 2>&1)
check "shows that no slave has this unit" 1 "time limit passed" $? "$out"

# A pseudo terminal has neither RS-485 nor RTS.
for option in -r -t; do
	out=$("$peer" "$example" -P none $option '{device}' 2>&1)
	code=$?
	case $out in "not supported"*) out=reason ;; esac
	check "shows that the driver cannot switch RS-485, with $option" 1 reason $code "$out"
done

out=$("$example" /dev/omnimodbus-none 2>&1)
code=$?
case $out in "system error: "?*) out=reason ;; esac
check "shows why the port does not open" 1 reason $code "$out"

for arguments in "" "-b 0 x" "-b 1x x" "-P x x" "-P 1 x" "-s 0 x" "-s 3 x" "-u 0 x" "-u 248 x" \
	"-n 126 x" "-n 0 x" "-a 65536 x" "x 65536" "x 1x" "x -1" "-x x"; do
	# Unquoted on purpose: one word for each argument.
	out=$("$example" $arguments 2>&1)
	code=$?
	case $out in *"usage: "*) out=usage ;; esac
	check "refuses the arguments '$arguments'" 2 usage $code "$out"
done

[ "$failures" -eq 0 ]
