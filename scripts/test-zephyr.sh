#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Builds the tests and examples for Zephyr with CMake and Ninja and runs them on Linux: in Zephyr's
# simulator, and for a 32-bit Arm board in QEMU. The Zephyr examples run against the examples for Linux,
# on 127.0.0.1 and on pseudo terminals. Also checks that the library uses no heap and has no writable
# data.
#
# Usage: ZEPHYR_BASE=<path of Zephyr> test-zephyr.sh [--quick] [argument for each Zephyr build]...
# In a Zephyr environment, no argument is needed.
#   --quick  runs the tests in the simulator only, and for the Arm board builds only the library with
#            all its parts.
root=$(cd "$(dirname "$0")/.." && pwd) || exit 1
[ -n "$ZEPHYR_BASE" ] || {
	echo "ZEPHYR_BASE is not set" >&2
	exit 2
}
native=native_sim/native/64
arm=qemu_cortex_m3
quick=
if [ "${1:-}" = --quick ]; then
	quick=1
	shift
fi
work=$(mktemp -d) || exit 1
pid=
pair=
failures=0

stop() {
	[ -z "$pid" ] || { kill "$pid" && wait "$pid"; } 2>/dev/null
	pid=
}
trap 'stop; pid=$pair; stop; rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

good() {
	echo "ok     $*"
}

# bad <what> <log>
bad() {
	echo "FAILED $1; the end of the output:"
	tail -n 40 "$2" | cut -c 1-300
	failures=$((failures + 1))
}

# build <name> <board> <folder> [argument]... : builds in $work/<name>
build() {
	name=$1
	board=$2
	folder=$3
	shift 3
	if cmake -G Ninja -S "$root/$folder" -B "$work/$name" -DBOARD="$board" \
		-DZEPHYR_EXTRA_MODULES="$root" "$@" >"$work/$name.log" 2>&1 &&
		cmake --build "$work/$name" >>"$work/$name.log" 2>&1; then
		if grep -E "warning: .*(omnimodbus|omb_)|(omnimodbus|omb_).*warning:" "$work/$name.log"; then
			bad "$name: warnings" "$work/$name.log"
			return 1
		fi
		good "$name: builds for $board"
		return 0
	fi
	bad "$name: does not build for $board" "$work/$name.log"
	return 1
}

# run <name> <seconds> <command>... : runs a test suite until it reports its result. The simulated
# device does not end by itself.
run() {
	name=$1
	seconds=$2
	shift 2
	timeout -k 5 "$seconds" "$@" </dev/null >"$work/$name.out" 2>&1 &
	pid=$!
	# The limit of 1 MB stops a test that prints without end.
	while kill -0 "$pid" 2>/dev/null && ! grep -q "PROJECT EXECUTION" "$work/$name.out" &&
		[ "$(wc -c <"$work/$name.out")" -lt 1000000 ]; do
		sleep 1
	done
	stop
	if grep -q "PROJECT EXECUTION SUCCESSFUL" "$work/$name.out"; then
		good "$name: $(grep "^SUITE " "$work/$name.out")"
	else
		bad "$name" "$work/$name.out"
	fi
}

# wait_for <file> : prints the port on which the server says that it listens
wait_for() {
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		port=$(sed -n 's/^listening on 127\.0\.0\.1 port \([0-9]*\).*/\1/p' "$1")
		if [ -n "$port" ]; then
			echo "$port"
			return
		fi
		sleep 1
	done
}

# wait_for_line <file> <text> : waits until a line of the file begins with the text
wait_for_line() {
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		grep -q "^$2" "$1" && return
		sleep 1
	done
}

# One build folder has 100 MB and more, so each is deleted after its use.
clean() {
	rm -rf "${work:?}/$1"
}

# compare <what> <expected> <file>
compare() {
	if [ "$(cat "$3")" = "$2" ]; then
		good "$1"
	else
		bad "$1" "$3"
	fi
}

if [ -z "$quick" ]; then
	# Combinations of the parts of the library: client, server, TCP and serial line. The one with
	# all parts follows below.
	for parts in nyyy ynyy yyny yyyn nnyy nyny nyyn ynny ynyn nnny nnnn; do
		last_three=${parts#?}
		last_two=${parts#??}
		build "parts_$parts" $arm tests/zephyr/parts -DCONFIG_OMNIMODBUS_CLIENT="${parts%???}" \
			-DCONFIG_OMNIMODBUS_SERVER="${last_three%??}" \
			-DCONFIG_OMNIMODBUS_TCP="${last_two%?}" \
			-DCONFIG_OMNIMODBUS_SERIAL="${parts#???}" "$@"
		clean "parts_$parts"
	done
	# Too few poll entries: Kconfig leaves TCP out, and the program would not link with it.
	build parts_with_one_poll_entry $arm tests/zephyr/parts -DCONFIG_ZVFS_POLL_MAX=1 "$@"
	clean parts_with_one_poll_entry
	build parts_without_network $arm tests/zephyr/parts -DCONFIG_NETWORKING=n "$@"
	clean parts_without_network
	# Without interrupts of the UART, Kconfig leaves the serial line out.
	build parts_without_uart_interrupts $arm tests/zephyr/parts -DCONFIG_UART_INTERRUPT_DRIVEN=n "$@"
	clean parts_without_uart_interrupts
	build parts_with_zephyr_modbus $arm tests/zephyr/parts -DCONFIG_MODBUS=y \
		-DCONFIG_MODBUS_RAW_ADU=y -DCONFIG_MODBUS_NUMOF_RAW_ADU=1 "$@"
	clean parts_with_zephyr_modbus
fi

# QUA-4 and QUA-5. This looks only at what the files of the library itself use. That Zephyr's resolver
# uses no heap for it, either, is what the tests with names.conf show on the Arm board.
build parts $arm tests/zephyr/parts -DCONFIG_ZVFS_EVENTFD=y \
	-DCONFIG_OMNIMODBUS_SERIAL_POLL=y "$@"
nm "$(find "$work/parts" -name libomnimodbus.a)" >"$work/names" 2>&1
clean parts
if ! grep -q " T omb_tcp_client_init$" "$work/names" ||
	! grep -q " T omb_serial_poll_entries$" "$work/names"; then
	bad "the library has no names to check" "$work/names"
elif grep -E " U (k_)?(malloc|calloc|realloc|free|aligned_alloc)$| [BbCDdGgSs] " "$work/names"; then
	bad "the library uses the heap or has writable data" "$work/names"
else
	good "the library uses no heap and has no writable data"
fi

# run_on <name> <board> <seconds> : runs the suite that is built in $work/<name>
run_on() {
	# timeout ends QEMU together with the build tool that started it.
	if [ "$2" = $native ]; then
		run "$1" "$3" "$work/$1/zephyr/zephyr.exe"
	else
		run "$1" "$3" cmake --build "$work/$1" --target run
	fi
}

boards="$native $arm"
[ -z "$quick" ] || boards=$native

# The serial line, with the time of a real one. unchecked: a driver that loses bytes when it is asked for
# errors. short: a receive buffer that does not hold a long frame. ticks: characters that are shorter than
# a tick of the kernel. They take 24 us, and QEMU runs one instruction in 64 ns, which is too slow for
# them; with the option, it takes 16 ns.
for board in $boards; do
	for kind in wait poll unchecked short ticks; do
		option=
		faster=
		[ $kind = wait ] || option=-DEXTRA_CONF_FILE=$kind.conf
		[ $kind$board != ticks$arm ] || faster=-DCONFIG_QEMU_ICOUNT_SHIFT=4
		name=serial_${kind}_${board%%/*}
		if build "$name" $board tests/zephyr/serial $option $faster "$@"; then
			run_on "$name" $board 180
		fi
		clean "$name"
	done
done

# Two UARTs of the Arm board, with their driver and interrupts
if [ -z "$quick" ]; then
	if build uart $arm tests/zephyr/uart "$@"; then
		run_on uart $arm 120
	fi
	clean uart
fi

# TCP on Zephyr's own network stack
for board in $boards; do
	short=${board%%/*}
	for kind in names ipv4; do
		option=-DEXTRA_CONF_FILE=names.conf
		[ $kind = names ] || option=-DCONFIG_NET_IPV6=n
		name=tcp_${kind}_$short
		if build "$name" $board tests/zephyr/tcp $option "$@"; then
			run_on "$name" $board 180
		fi
		clean "$name"
	done
done

# The examples
cmake -S "$root" -B "$work/linux" >"$work/linux.log" 2>&1 &&
	cmake --build "$work/linux" --target omnimodbus_tcp_client omnimodbus_tcp_server \
		omnimodbus_rtu_master omnimodbus_rtu_slave omnimodbus_pty_pair >>"$work/linux.log" 2>&1 ||
	bad "the examples for Linux do not build" "$work/linux.log"
linux_client=$work/linux/examples/omnimodbus_tcp_client
linux_server=$work/linux/examples/omnimodbus_tcp_server

"$linux_server" -p 0 127.0.0.1 >"$work/server.out" 2>&1 &
pid=$!
port=$(wait_for "$work/server.out")
if build client $native examples/tcp_client/zephyr -DCONFIG_EXAMPLE_PORT="${port:-1}" \
	-DCONFIG_EXAMPLE_REGISTER=5 -DCONFIG_EXAMPLE_VALUE=1234 -DCONFIG_EXAMPLE_QUANTITY=3 "$@"; then
	timeout -k 5 5 "$work/client/zephyr/zephyr.exe" </dev/null 2>&1 | head -c 100000 |
		grep "^[0-9]*: \|errno" >"$work/client.out"
	compare "the client on Zephyr writes to and reads from the server on Linux" "5: 1234
6: 60
7: 70" "$work/client.out"
	"$linux_client" -p "${port:-1}" -a 5 127.0.0.1 >"$work/client.out" 2>&1
	compare "the server on Linux has the value" "5: 1234" "$work/client.out"
fi
stop
clean client

if build server $native examples/tcp_server/zephyr -DCONFIG_EXAMPLE_PORT=0 "$@"; then
	timeout -k 5 60 "$work/server/zephyr/zephyr.exe" </dev/null >"$work/server.out" 2>&1 &
	pid=$!
	port=$(wait_for "$work/server.out")
	"$linux_client" -p "${port:-1}" -a 10 -n 4 127.0.0.1 11 22 33 >"$work/client.out" 2>&1
	compare "the client on Linux writes to and reads from the server on Zephyr" "10: 11
11: 22
12: 33
13: 130" "$work/client.out"
	"$linux_client" -p "${port:-1}" -a 100 127.0.0.1 >"$work/client.out" 2>&1
	compare "the server on Zephyr refuses an address that it does not have" \
		"exception 2: illegal data address" "$work/client.out"
	stop
fi
clean server

# The serial line between two pseudo terminals
linux_master=$work/linux/examples/omnimodbus_rtu_master
linux_slave=$work/linux/examples/omnimodbus_rtu_slave
"$work/linux/tests/omnimodbus_pty_pair" >"$work/pair.out" 2>&1 &
pair=$!
wait_for_line "$work/pair.out" "serial line"
slave_end=$(sed -n 's/^serial line between \([^ ]*\) and .*/\1/p' "$work/pair.out")
master_end=$(sed -n 's/^serial line between .* and \([^ ;]*\);.*/\1/p' "$work/pair.out")

"$linux_slave" -P none "$slave_end" >"$work/slave.out" 2>&1 &
pid=$!
if build master $native examples/rtu_master/zephyr -DCONFIG_EXAMPLE_REGISTER=5 \
	-DCONFIG_EXAMPLE_VALUE=1234 -DCONFIG_EXAMPLE_QUANTITY=3 "$@"; then
	timeout -k 5 5 "$work/master/zephyr/zephyr.exe" --modbus_port="$master_end" </dev/null 2>&1 |
		head -c 100000 | grep "^[0-9]*: \|errno" >"$work/master.out"
	compare "the master on Zephyr writes to and reads from the slave on Linux" "5: 1234
6: 60
7: 70" "$work/master.out"
	"$linux_master" -P none -a 5 "$master_end" >"$work/master.out" 2>&1
	compare "the slave on Linux has the value" "5: 1234" "$work/master.out"
fi
stop
clean master

if build slave $native examples/rtu_slave/zephyr "$@"; then
	timeout -k 5 60 "$work/slave/zephyr/zephyr.exe" --modbus_port="$slave_end" </dev/null \
		>"$work/slave.out" 2>&1 &
	pid=$!
	wait_for_line "$work/slave.out" "unit 1"
	"$linux_master" -P none -a 10 -n 4 "$master_end" 11 22 33 >"$work/master.out" 2>&1
	compare "the master on Linux writes to and reads from the slave on Zephyr" "10: 11
11: 22
12: 33
13: 130" "$work/master.out"
	"$linux_master" -P none -a 100 "$master_end" >"$work/master.out" 2>&1
	compare "the slave on Zephyr refuses an address that it does not have" \
		"exception 2: illegal data address" "$work/master.out"
	stop
fi

[ "$failures" -eq 0 ] && echo "all passed${quick:+ (quick)}" || {
	echo "$failures failed"
	exit 1
}
