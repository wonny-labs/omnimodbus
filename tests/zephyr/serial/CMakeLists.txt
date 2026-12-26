# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(omnimodbus_serial)

target_sources(app PRIVATE src/line.c src/main.c src/header.cpp)
target_sources_ifdef(CONFIG_OMNIMODBUS_SERIAL_POLL app PRIVATE src/poll.c)
