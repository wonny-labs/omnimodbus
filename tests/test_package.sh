#!/bin/sh
# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
#
# Installs the library from its build folder into a new temporary folder, and builds and runs a
# program that finds it there with find_package(). Then the same program with the library as a
# subdirectory, which installs nothing unless it is asked to. Then a static and a shared library, each
# installed and used through its CMake package and, if this computer has it, through pkg-config.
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

step="checking that the licence is installed"
cmp "$root/LICENSE" "$(find "$folder/moved" -name LICENSE)"

step="building a program with the library as a subdirectory"
build_and_run "$folder/subdirectory" -DLIBRARY_FOLDER="$root"

step="checking that a subdirectory installs nothing"
"$cmake" --install "$folder/subdirectory" --prefix "$folder/nothing"
[ -z "$(find "$folder/nothing" -type f 2>/dev/null)" ]

step="checking that a subdirectory installs the library if asked to"
"$cmake" -DOMNIMODBUS_INSTALL=ON "$folder/subdirectory"
"$cmake" --install "$folder/subdirectory" --prefix "$folder/asked"
[ -n "$(find "$folder/asked" -name omnimodbus-config.cmake)" ]

if ! command -v pkg-config >/dev/null 2>&1; then
	echo "pkg-config: not tested, because it is not installed"
fi
# A build of its own for each kind: the one of the tests can have sanitizers, which pkg-config does not
# know.
for shared in OFF ON; do
	step="building and installing the library with BUILD_SHARED_LIBS=$shared"
	place=$folder/shared-$shared
	"$cmake" -S "$root" -B "$place/build" -G "$generator" -DCMAKE_C_COMPILER="$compiler" \
		-DCMAKE_BUILD_TYPE="$type" -DBUILD_SHARED_LIBS=$shared \
		-DOMNIMODBUS_BUILD_TESTS=OFF -DOMNIMODBUS_BUILD_EXAMPLES=OFF
	"$cmake" --build "$place/build"
	"$cmake" --install "$place/build" --prefix "$place/installed"
	mv "$place/installed" "$place/moved"

	step="checking the kind of the library with BUILD_SHARED_LIBS=$shared"
	static_files=$(find "$place/moved" -name 'libomnimodbus.a')
	# The name that a program asks for at its start has the whole version: Linux and macOS.
	shared_files=$(find "$place/moved" -name "libomnimodbus.so.$version*" \
		-o -name "libomnimodbus.$version*.dylib")
	if [ $shared = ON ]; then
		[ -z "$static_files" ]
		[ -n "$shared_files" ]
	else
		[ -n "$static_files" ]
		[ -z "$shared_files" ]
	fi

	step="using the package with BUILD_SHARED_LIBS=$shared"
	build_and_run "$place/with-package" -DCMAKE_PREFIX_PATH="$place/moved" \
		-DLIBRARY_VERSION="$version"

	step="using pkg-config with BUILD_SHARED_LIBS=$shared"
	file=$(find "$place/moved" -name omnimodbus.pc)
	[ -n "$file" ]
	if command -v pkg-config >/dev/null 2>&1; then
		PKG_CONFIG_PATH=$(dirname "$file")
		export PKG_CONFIG_PATH
		[ "$(pkg-config --modversion omnimodbus)" = "$version" ]
		# Without quotes, because the output has several options.
		"$compiler" -o "$place/with-pkg-config" "$user/main.c" \
			$(pkg-config --cflags --libs omnimodbus) \
			-Wl,-rpath,"$(pkg-config --variable=libdir omnimodbus)"
		"$place/with-pkg-config"
	fi
done

echo "ok"
