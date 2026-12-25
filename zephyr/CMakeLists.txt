# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
if(CONFIG_OMNIMODBUS)
  zephyr_library_named(omnimodbus)
  zephyr_library_sources(
    ../src/convert.c
    ../src/pdu.c
    ../src/result.c
    ../src/rtu_frame.c
    ../src/tcp_frame.c
  )
  # A value cut to fewer bits is how a length check goes wrong, so it must not happen silently.
  zephyr_library_compile_options(-Wconversion -Wshadow)
  zephyr_include_directories(../include)
endif()
