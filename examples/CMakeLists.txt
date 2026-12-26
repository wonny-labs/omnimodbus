# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
if(UNIX)
  foreach(role IN ITEMS client server)
    add_executable(omnimodbus_tcp_${role} tcp_${role}/linux.c tcp_${role}/${role}.c)
    target_link_libraries(omnimodbus_tcp_${role} PRIVATE omnimodbus)
  endforeach()
  add_executable(omnimodbus_rtu_master rtu_master/linux.c tcp_client/client.c)
  target_link_libraries(omnimodbus_rtu_master PRIVATE omnimodbus)
  add_executable(omnimodbus_rtu_slave rtu_slave/linux.c tcp_server/server.c)
  target_link_libraries(omnimodbus_rtu_slave PRIVATE omnimodbus)
endif()
