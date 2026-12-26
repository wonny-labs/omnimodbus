# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
if(UNIX)
  foreach(role IN ITEMS client server)
    add_executable(omnimodbus_tcp_${role} tcp_${role}/linux.c tcp_${role}/${role}.c)
    target_link_libraries(omnimodbus_tcp_${role} PRIVATE omnimodbus)
  endforeach()
endif()
