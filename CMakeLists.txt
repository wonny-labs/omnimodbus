# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
# Build without Zephyr. A Zephyr build uses zephyr/CMakeLists.txt instead.
cmake_minimum_required(VERSION 3.20.0)
# project() takes numbers only, so the mark of a pre-release has a line of its own. The same version is
# in include/omnimodbus/version.h.
project(omnimodbus VERSION 0.2.0 LANGUAGES C)
set(omnimodbus_version_text "${omnimodbus_VERSION}-beta")

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(omnimodbus_is_top_level ON)
else()
  set(omnimodbus_is_top_level OFF)
endif()
# The parts that a build can leave out. The messages and frames are always there.
option(OMNIMODBUS_CLIENT "Build the client, also the master of a serial line" ON)
option(OMNIMODBUS_SERVER "Build the server, also the slave of a serial line" ON)
# The transports need POSIX sockets and terminals; the rest needs no operating system.
include(CMakeDependentOption)
cmake_dependent_option(OMNIMODBUS_TCP "Build the TCP transport" ON UNIX OFF)
cmake_dependent_option(OMNIMODBUS_SERIAL "Build the transport for a serial port" ON UNIX OFF)
if(OMNIMODBUS_CLIENT AND OMNIMODBUS_SERVER
    AND (NOT UNIX OR (OMNIMODBUS_TCP AND OMNIMODBUS_SERIAL)))
  set(omnimodbus_is_whole ON)
else()
  set(omnimodbus_is_whole OFF)
endif()

if(omnimodbus_is_top_level AND omnimodbus_is_whole)
  set(omnimodbus_build_programs ON)
else()
  set(omnimodbus_build_programs OFF)
endif()
option(OMNIMODBUS_BUILD_TESTS "Build the tests of the Modbus library" ${omnimodbus_build_programs})
option(OMNIMODBUS_BUILD_EXAMPLES "Build the example programs" ${omnimodbus_build_programs})
foreach(name IN ITEMS OMNIMODBUS_BUILD_TESTS OMNIMODBUS_BUILD_EXAMPLES)
  if(${name} AND NOT omnimodbus_is_whole)
    message(FATAL_ERROR "${name} needs all parts of the library. Set it to OFF to leave one out.")
  endif()
endforeach()
option(OMNIMODBUS_INSTALL "Install the library and its CMake package" ${omnimodbus_is_top_level})
# "address,undefined" for both. A value and not a switch, because a host may lack a working one.
set(OMNIMODBUS_SANITIZERS "" CACHE STRING "Sanitizers for library and tests, as for -fsanitize=")

add_library(omnimodbus STATIC
  src/convert.c
  src/pdu.c
  src/result.c
  src/rtu_frame.c
  src/tcp_frame.c
  src/transport.c
)
if(OMNIMODBUS_CLIENT)
  target_sources(omnimodbus PRIVATE src/client.c src/client_line.c)
endif()
if(OMNIMODBUS_SERVER)
  target_sources(omnimodbus PRIVATE src/server.c src/server_line.c src/tables.c)
endif()
if(OMNIMODBUS_TCP)
  target_sources(omnimodbus PRIVATE src/tcp.c)
endif()
if(OMNIMODBUS_SERIAL)
  # On another system than Linux, it has no RS-485 and only the usual baud rates.
  target_sources(omnimodbus PRIVATE src/serial_linux.c src/serial_linux_baud.c)
endif()
add_library(omnimodbus::omnimodbus ALIAS omnimodbus)
target_include_directories(omnimodbus PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(omnimodbus PUBLIC c_std_99)

if(OMNIMODBUS_INSTALL)
  include(GNUInstallDirs)
  include(CMakePackageConfigHelpers)
  set(omnimodbus_package_dir ${CMAKE_INSTALL_LIBDIR}/cmake/omnimodbus)
  install(TARGETS omnimodbus EXPORT omnimodbus-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    PATTERN serial_zephyr.h EXCLUDE)
  install(EXPORT omnimodbus-targets NAMESPACE omnimodbus::
    DESTINATION ${omnimodbus_package_dir})
  configure_package_config_file(cmake/omnimodbus-config.cmake.in omnimodbus-config.cmake
    INSTALL_DESTINATION ${omnimodbus_package_dir})
  # Until 1.0, a new minor version can change the calls. From then on: SameMajorVersion.
  write_basic_package_version_file(omnimodbus-config-version.cmake
    COMPATIBILITY SameMinorVersion)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/omnimodbus-config.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/omnimodbus-config-version.cmake
    DESTINATION ${omnimodbus_package_dir})
endif()

if(OMNIMODBUS_BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()

if(OMNIMODBUS_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
