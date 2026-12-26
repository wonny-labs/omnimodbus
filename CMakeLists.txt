# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
# Build without Zephyr. A Zephyr build uses zephyr/CMakeLists.txt instead.
cmake_minimum_required(VERSION 3.20.0)
project(omnimodbus LANGUAGES C)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(omnimodbus_is_top_level ON)
else()
  set(omnimodbus_is_top_level OFF)
endif()
option(OMNIMODBUS_BUILD_TESTS "Build the tests of the Modbus library" ${omnimodbus_is_top_level})
option(OMNIMODBUS_BUILD_EXAMPLES "Build the example programs" ${omnimodbus_is_top_level})
# "address,undefined" for both. A value and not a switch, because a host may lack a working one.
set(OMNIMODBUS_SANITIZERS "" CACHE STRING "Sanitizers for library and tests, as for -fsanitize=")

add_library(omnimodbus STATIC
  src/client.c
  src/convert.c
  src/pdu.c
  src/result.c
  src/rtu_frame.c
  src/server.c
  src/tables.c
  src/tcp_frame.c
)
if(UNIX)
  # The transports need POSIX sockets and terminals; the rest needs no operating system. On another
  # system than Linux, the serial one has no RS-485 and only the usual baud rates.
  target_sources(omnimodbus PRIVATE src/serial_linux.c src/serial_linux_baud.c src/tcp.c)
endif()
add_library(omnimodbus::omnimodbus ALIAS omnimodbus)
target_include_directories(omnimodbus PUBLIC include)
target_compile_features(omnimodbus PUBLIC c_std_99)

if(OMNIMODBUS_BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()

if(OMNIMODBUS_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
