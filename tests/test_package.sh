#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Installs the library from its build folder into a new temporary folder, and builds and runs a
# program that finds it there with find_package(). Then the same program with the library as a
# subdirectory, which installs nothing unless it is asked to.
# Usage: test_package.sh <cmake> <generator> <C compiler> <build type> <version> <folder of the
#        library> <its build folder>
set -eu
cmake=$1
generator=$2
compiler=$3
type=$4
version=$5
root=$6
library=$7
user=$root/tests/package
# It would move the installation to another place.
unset DESTDIR

folder=$(mktemp -d)
trap 'code=$?; rm -rf "$folder"; [ "$code" -eq 0 ] || echo "FAILED while $step"' EXIT
trap 'exit 1' HUP INT TERM

# build_and_run <build folder> <option>...
build_and_run() {
	build=$1
	shift
	"$cmake" -S "$user" -B "$build" -G "$generator" -DCMAKE_C_COMPILER="$compiler" \
		-DCMAKE_BUILD_TYPE="$type" -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$build/bin" "$@"
	"$cmake" --build "$build"
	"$build/bin/package_user"
}

step="installing the library"
"$cmake" --install "$library" --prefix "$folder/installed"
# A package can be moved, for example into the image of a device.
mv "$folder/installed" "$folder/moved"

step="building a program with the installed library"
build_and_run "$folder/with-package" -DCMAKE_PREFIX_PATH="$folder/moved" -DLIBRARY_VERSION="$version"
grep "^omnimodbus_DIR:PATH=$folder/moved/" "$folder/with-package/CMakeCache.txt"

step="building a program with the library as a subdirectory"
build_and_run "$folder/subdirectory" -DLIBRARY_FOLDER="$root"

step="checking that a subdirectory installs nothing"
"$cmake" --install "$folder/subdirectory" --prefix "$folder/nothing"
[ -z "$(find "$folder/nothing" -type f 2>/dev/null)" ]

step="checking that a subdirectory installs the library if asked to"
"$cmake" -DOMNIMODBUS_INSTALL=ON "$folder/subdirectory"
"$cmake" --install "$folder/subdirectory" --prefix "$folder/asked"
[ -n "$(find "$folder/asked" -name omnimodbus-config.cmake)" ]

echo "ok"
