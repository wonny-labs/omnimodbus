#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Builds the library with every combination of its parts, in a new temporary folder, and checks that
# it has the functions of these parts and no others (ROL-3).
# Usage: test_build_options.sh <cmake> <generator> <C compiler> <nm> <folder of the library>
cmake=$1
generator=$2
compiler=$3
nm=$4
root=$5
failures=0
build=$(mktemp -d) || exit 1
trap 'rm -rf "$build"' EXIT
trap 'exit 1' HUP INT TERM

# One function for each part. The codec cannot be left out.
functions="codec:omnimodbus_server_reply client:omnimodbus_client_open server:omnimodbus_server_open
tcp:omnimodbus_tcp_client serial:omnimodbus_serial_linux"

# check <parts that are left out> <option>...
check() {
	without=" $1 "
	shift
	folder=$build/library
	rm -rf "$folder"
	if ! "$cmake" -S "$root" -B "$folder" -G "$generator" -DCMAKE_C_COMPILER="$compiler" \
		"$@" >"$build/log" 2>&1 || ! "$cmake" --build "$folder" >>"$build/log" 2>&1; then
		tail -n 40 "$build/log"
		echo "FAILED to build with $*"
		failures=$((failures + 1))
		return
	fi
	# macOS puts an underscore before each name.
	names=$("$nm" -g "$folder/libomnimodbus.a" 2>/dev/null | sed -n 's/^.* [TDRSB] _*//p')
	for function in $functions; do
		part=${function%%:*}
		name=${function#*:}
		expected=there
		found=absent
		case $without in *" $part "*) expected=absent ;; esac
		if echo "$names" | grep -qx "$name"; then
			found=there
		fi
		if [ $found = $expected ]; then
			echo "ok     $*: $name is $found"
		else
			echo "FAILED $*: $name is $found"
			failures=$((failures + 1))
		fi
	done
}

for client in ON OFF; do
	for server in ON OFF; do
		for tcp in ON OFF; do
			for serial in ON OFF; do
				without=
				[ $client = ON ] || without="$without client"
				[ $server = ON ] || without="$without server"
				[ $tcp = ON ] || without="$without tcp"
				[ $serial = ON ] || without="$without serial"
				check "$without" -DOMNIMODBUS_CLIENT=$client \
					-DOMNIMODBUS_SERVER=$server -DOMNIMODBUS_TCP=$tcp \
					-DOMNIMODBUS_SERIAL=$serial
			done
		done
	done
done

# The tests and examples need every part, so this must not give half of them without a word.
for what in TESTS EXAMPLES; do
	if "$cmake" -S "$root" -B "$build/$what" -G "$generator" -DCMAKE_C_COMPILER="$compiler" \
		-DOMNIMODBUS_BUILD_$what=ON -DOMNIMODBUS_SERVER=OFF >"$build/log" 2>&1; then
		echo "FAILED OMNIMODBUS_BUILD_$what without the server gives no error"
		failures=$((failures + 1))
	else
		grep -q "OMNIMODBUS_BUILD_$what" "$build/log" || {
			tail -n 40 "$build/log"
			echo "FAILED the error does not name OMNIMODBUS_BUILD_$what"
			failures=$((failures + 1))
		}
	fi
done

[ "$failures" -eq 0 ]
