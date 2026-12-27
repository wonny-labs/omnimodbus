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
    ../src/transport.c
  )
  zephyr_library_sources_ifdef(CONFIG_OMNIMODBUS_CLIENT ../src/client.c
    ../src/client_line.c)
  zephyr_library_sources_ifdef(CONFIG_OMNIMODBUS_SERVER ../src/server.c
    ../src/server_line.c ../src/tables.c)
  zephyr_library_sources_ifdef(CONFIG_OMNIMODBUS_TCP ../src/tcp.c)
  zephyr_library_sources_ifdef(CONFIG_OMNIMODBUS_SERIAL ../src/serial_zephyr.c)
  # A value cut to fewer bits is how a length check goes wrong, so it must not happen silently.
  zephyr_library_compile_options(-Wconversion -Wshadow)
  # Zephyr's own headers do not pass this check. The CMake build for Linux checks the shared part.
  set_source_files_properties(../src/tcp.c ../src/serial_zephyr.c PROPERTIES
    COMPILE_OPTIONS "-Wno-conversion;-Wno-sign-conversion")
  zephyr_include_directories(../include)
endif()
