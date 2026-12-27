# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
# The project of a user, for test_package.sh. It takes the library from an installed package, or as a
# subdirectory if LIBRARY_FOLDER is set.
cmake_minimum_required(VERSION 3.20)
project(package_user LANGUAGES C)

if(LIBRARY_FOLDER)
  add_subdirectory("${LIBRARY_FOLDER}" omnimodbus)
else()
  # Until 1.0, another minor version can have other calls.
  find_package(omnimodbus 0.1 QUIET)
  if(omnimodbus_FOUND)
    message(FATAL_ERROR "The package says that it can replace version 0.1.")
  endif()
  find_package(omnimodbus ${LIBRARY_VERSION} EXACT REQUIRED)
  # The warnings of the library's own tests must not become those of its users.
  get_target_property(options omnimodbus::omnimodbus INTERFACE_COMPILE_OPTIONS)
  if(options MATCHES "-W")
    message(FATAL_ERROR "The package gives its users the options ${options}")
  endif()
endif()

add_executable(package_user main.c)
target_link_libraries(package_user PRIVATE omnimodbus::omnimodbus)
