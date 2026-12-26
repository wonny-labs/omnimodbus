# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(omnimodbus_rtu_master)

target_sources(app PRIVATE main.c ../../tcp_client/client.c)
target_include_directories(app PRIVATE ../../tcp_client ../../rtu_slave/zephyr)
