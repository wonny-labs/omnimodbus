# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(omnimodbus_serial)

if(CONFIG_SYS_CLOCK_TICKS_PER_SEC EQUAL 2000)
  # Slow ticks: the line of the other tests needs faster ones.
  target_sources(app PRIVATE src/line.c src/ticks.c)
else()
  target_sources(app PRIVATE src/line.c src/main.c src/header.cpp)
  target_sources_ifdef(CONFIG_OMNIMODBUS_SERIAL_POLL app PRIVATE src/poll.c)
endif()
