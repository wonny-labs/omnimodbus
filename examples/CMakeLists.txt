# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
if(UNIX)
  foreach(name IN ITEMS tcp_client tcp_server rtu_master rtu_slave requests monitor
      own_data_server event_loop gateway)
    add_executable(omnimodbus_${name} ${name}/linux.c)
    target_link_libraries(omnimodbus_${name} PRIVATE omnimodbus)
  endforeach()
  target_sources(omnimodbus_rtu_master PRIVATE rtu_master/client.c)
  target_sources(omnimodbus_rtu_slave PRIVATE rtu_slave/server.c)
endif()
