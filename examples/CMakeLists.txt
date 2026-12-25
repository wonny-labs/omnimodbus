# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
if(UNIX)
  add_executable(omnimodbus_tcp_client tcp_client/linux.c tcp_client/client.c)
  target_link_libraries(omnimodbus_tcp_client PRIVATE omnimodbus)
endif()
