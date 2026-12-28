# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
set(CMAKE_C_EXTENSIONS OFF)

# PUBLIC, so that the test programs get the same options as the library. An installed package does not
# hand them on to its users.
target_compile_options(omnimodbus PUBLIC "$<BUILD_INTERFACE:-Wall;-Wextra;-Wpedantic;-Werror>")
if(OMNIMODBUS_SANITIZERS)
  # No recovery: a finding ends the test with an error instead of a message only.
  target_compile_options(omnimodbus PUBLIC -g -fno-omit-frame-pointer
    -fsanitize=${OMNIMODBUS_SANITIZERS} -fno-sanitize-recover=all)
  target_link_options(omnimodbus PUBLIC -fsanitize=${OMNIMODBUS_SANITIZERS})
endif()
# A value cut to fewer bits is how a length check goes wrong, so it must not happen silently.
target_compile_options(omnimodbus PRIVATE -Wconversion -Wshadow)

# Target names are global in CMake, so these must not clash with the targets of a parent project.
set(tests client convert random result rtu_client rtu_frame rtu_random rtu_server
  server tables tcp_client tcp_client_calls tcp_frame tcp_server transport
  umbrella version)
if(UNIX)
  # The three with sockets use the loopback interface only. server_lock has a second thread, and
  # threads has eight. serial_port, serial_server and threads have pseudo terminals.
  list(APPEND tests serial_calls serial_port serial_rts serial_server server_lock
    tcp_server_socket tcp_socket threads)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  list(APPEND tests serial_baud)
endif()
foreach(name IN LISTS tests)
  add_executable(omnimodbus_test_${name} test_${name}.c)
  target_link_libraries(omnimodbus_test_${name} PRIVATE omnimodbus)
  add_test(NAME omnimodbus.${name} COMMAND omnimodbus_test_${name})
endforeach()
# As C99, also when the rest is built as a later standard; it has an #error for that.
set_target_properties(omnimodbus_test_umbrella PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_compile_definitions(omnimodbus_test_version PRIVATE
  OMB_TEST_VERSION="${omnimodbus_version_text}")
if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(omnimodbus_test_server_lock PRIVATE Threads::Threads)
  target_link_libraries(omnimodbus_test_threads PRIVATE Threads::Threads)
  # Ends a test that hangs.
  set_tests_properties(omnimodbus.serial_port omnimodbus.serial_server omnimodbus.server_lock
    omnimodbus.tcp_server_socket omnimodbus.tcp_socket omnimodbus.threads PROPERTIES TIMEOUT 60)
endif()

# Every combination of the parts that a build can leave out. This builds the library 16 more times.
if(UNIX)
  add_test(NAME omnimodbus.build_options
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_build_options.sh ${CMAKE_COMMAND}
      ${CMAKE_GENERATOR} ${CMAKE_C_COMPILER} ${CMAKE_NM} ${omnimodbus_SOURCE_DIR})
  set_tests_properties(omnimodbus.build_options PROPERTIES TIMEOUT 600)
endif()

# The installed package, in a program of its own.
if(UNIX AND OMNIMODBUS_INSTALL)
  add_test(NAME omnimodbus.package
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_package.sh ${CMAKE_COMMAND} ${CMAKE_GENERATOR}
      ${CMAKE_C_COMPILER} $<CONFIG> ${omnimodbus_VERSION} ${omnimodbus_SOURCE_DIR}
      ${omnimodbus_BINARY_DIR})
  set_tests_properties(omnimodbus.package PROPERTIES TIMEOUT 300)
endif()

# Every header in C++. The library itself needs only a C compiler.
include(CheckLanguage)
check_language(CXX)
if(CMAKE_CXX_COMPILER)
  enable_language(CXX)
  file(GLOB headers CONFIGURE_DEPENDS "${omnimodbus_SOURCE_DIR}/include/omnimodbus/*.h")
  set(all_headers "")
  foreach(header IN LISTS headers)
    get_filename_component(header "${header}" NAME)
    # Two need POSIX, and one needs Zephyr; tests/zephyr/serial has it in C++.
    if(NOT header STREQUAL "serial_zephyr.h" AND
       (UNIX OR NOT header MATCHES "^(tcp|serial_linux)\\.h$"))
      string(APPEND all_headers "#include <omnimodbus/${header}>\n")
    endif()
  endforeach()
  file(CONFIGURE OUTPUT cpp/all_headers.h CONTENT "${all_headers}" @ONLY)
  add_executable(omnimodbus_test_headers test_headers.cpp)
  target_include_directories(omnimodbus_test_headers PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/cpp")
  target_link_libraries(omnimodbus_test_headers PRIVATE omnimodbus)
  set_target_properties(omnimodbus_test_headers PROPERTIES CXX_STANDARD 11
    CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  add_test(NAME omnimodbus.headers_cpp COMMAND omnimodbus_test_headers)
  set_tests_properties(omnimodbus.headers_cpp PROPERTIES TIMEOUT 60)
  # omnimodbus.h in C++; the list of tests above has it in C.
  add_executable(omnimodbus_test_umbrella_cpp test_umbrella.cpp)
  target_link_libraries(omnimodbus_test_umbrella_cpp PRIVATE omnimodbus)
  set_target_properties(omnimodbus_test_umbrella_cpp PROPERTIES CXX_STANDARD 11
    CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  add_test(NAME omnimodbus.umbrella_cpp COMMAND omnimodbus_test_umbrella_cpp)
else()
  message(STATUS "C++ test of the headers: left out, because there is no C++ compiler")
endif()

# Fuzz targets. Without a fuzzer, each runs a fixed row of random inputs.
option(OMNIMODBUS_LIBFUZZER "Build the fuzz targets with libFuzzer; needs Clang" OFF)
set(fuzzed_library omnimodbus)
if(OMNIMODBUS_LIBFUZZER)
  # Code compiled for libFuzzer needs its runtime, which has a main() of its own. So the fuzz
  # targets get a copy of the library, and all other programs stay without the fuzzer.
  set(fuzzed_library omnimodbus_fuzzed)
  get_target_property(sources omnimodbus SOURCES)
  list(TRANSFORM sources PREPEND "${omnimodbus_SOURCE_DIR}/")
  add_library(omnimodbus_fuzzed STATIC ${sources})
  target_include_directories(omnimodbus_fuzzed PUBLIC ${omnimodbus_SOURCE_DIR}/include)
  target_compile_features(omnimodbus_fuzzed PUBLIC c_std_99)
  target_compile_options(omnimodbus_fuzzed PUBLIC
    $<TARGET_PROPERTY:omnimodbus,INTERFACE_COMPILE_OPTIONS> -g -fsanitize=fuzzer-no-link)
  target_link_options(omnimodbus_fuzzed PUBLIC
    $<TARGET_PROPERTY:omnimodbus,INTERFACE_LINK_OPTIONS>)
endif()
foreach(name IN ITEMS reply_check request rtu_client rtu_requests rtu_server tcp_client tcp_decoder
    tcp_server)
  set(target omnimodbus_fuzz_${name})
  add_executable(${target} fuzz/fuzz_${name}.c)
  target_link_libraries(${target} PRIVATE ${fuzzed_library})
  if(OMNIMODBUS_LIBFUZZER)
    target_link_options(${target} PRIVATE -fsanitize=fuzzer)
    add_test(NAME omnimodbus.fuzz_${name} COMMAND ${target} -runs=100000)
  else()
    target_sources(${target} PRIVATE fuzz/driver.c)
    add_test(NAME omnimodbus.fuzz_${name} COMMAND ${target})
  endif()
endforeach()

if(UNIX)
  add_executable(omnimodbus_tcp_peer tcp_peer.c)
  target_link_libraries(omnimodbus_tcp_peer PRIVATE omnimodbus)
  if(TARGET omnimodbus_tcp_client)
    add_test(NAME omnimodbus.example_tcp_client
      COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_example_tcp_client.sh
        $<TARGET_FILE:omnimodbus_tcp_peer> $<TARGET_FILE:omnimodbus_tcp_client>)
    add_test(NAME omnimodbus.example_tcp_server
      COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_example_tcp_server.sh
        $<TARGET_FILE:omnimodbus_tcp_server> $<TARGET_FILE:omnimodbus_tcp_client>)
    add_test(NAME omnimodbus.example_requests
      COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_example_requests.sh
        $<TARGET_FILE:omnimodbus_tcp_server> $<TARGET_FILE:omnimodbus_requests>)
    add_test(NAME omnimodbus.example_own_data_server
      COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_example_own_data_server.sh
        $<TARGET_FILE:omnimodbus_own_data_server> $<TARGET_FILE:omnimodbus_monitor>
        $<TARGET_FILE:omnimodbus_tcp_client>)
    add_test(NAME omnimodbus.example_event_loop
      COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_example_event_loop.sh
        $<TARGET_FILE:omnimodbus_tcp_server> $<TARGET_FILE:omnimodbus_event_loop>)
    set_tests_properties(omnimodbus.example_tcp_client omnimodbus.example_tcp_server
      omnimodbus.example_requests omnimodbus.example_own_data_server
      omnimodbus.example_event_loop PROPERTIES TIMEOUT 60)
  endif()
  add_executable(omnimodbus_rtu_peer rtu_peer.c)
  target_link_libraries(omnimodbus_rtu_peer PRIVATE omnimodbus)
  if(TARGET omnimodbus_rtu_master)
    add_test(NAME omnimodbus.example_rtu_master
      COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_example_rtu_master.sh
        $<TARGET_FILE:omnimodbus_rtu_peer> $<TARGET_FILE:omnimodbus_rtu_master>)
    set_tests_properties(omnimodbus.example_rtu_master PROPERTIES TIMEOUT 60)
  endif()
  # Also to try the examples by hand; see doc/getting-started.md.
  add_executable(omnimodbus_pty_pair pty_pair.c)
  target_link_libraries(omnimodbus_pty_pair PRIVATE omnimodbus)
  if(TARGET omnimodbus_rtu_slave)
    add_test(NAME omnimodbus.example_rtu_slave
      COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_example_rtu_slave.sh
        $<TARGET_FILE:omnimodbus_pty_pair> $<TARGET_FILE:omnimodbus_rtu_slave>
        $<TARGET_FILE:omnimodbus_rtu_master>)
    add_executable(omnimodbus_gateway_client gateway_client.c)
    target_link_libraries(omnimodbus_gateway_client PRIVATE omnimodbus)
    add_test(NAME omnimodbus.example_gateway
      COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_example_gateway.sh
        $<TARGET_FILE:omnimodbus_pty_pair> $<TARGET_FILE:omnimodbus_rtu_slave>
        $<TARGET_FILE:omnimodbus_gateway> $<TARGET_FILE:omnimodbus_tcp_client>
        $<TARGET_FILE:omnimodbus_gateway_client>)
    set_tests_properties(omnimodbus.example_rtu_slave omnimodbus.example_gateway
      PROPERTIES TIMEOUT 120)
  endif()

  # Client and server of this library against each other, over TCP and over a serial line.
  foreach(role IN ITEMS client other_codes_client server)
    add_executable(omnimodbus_interop_${role} interop/${role}.c)
    target_link_libraries(omnimodbus_interop_${role} PRIVATE omnimodbus)
  endforeach()
  add_test(NAME omnimodbus.interop_tcp
    COMMAND omnimodbus_interop_server $<TARGET_FILE:omnimodbus_interop_client> {port})
  add_test(NAME omnimodbus.interop_rtu
    COMMAND omnimodbus_pty_pair $<TARGET_FILE:omnimodbus_interop_server> -d {a} 17
      -- $<TARGET_FILE:omnimodbus_interop_client> {b} 17)
  add_test(NAME omnimodbus.interop_other_codes_tcp
    COMMAND omnimodbus_interop_server $<TARGET_FILE:omnimodbus_interop_other_codes_client> {port})
  add_test(NAME omnimodbus.interop_other_codes_rtu
    COMMAND omnimodbus_pty_pair $<TARGET_FILE:omnimodbus_interop_server> -d {a} 17
      -- $<TARGET_FILE:omnimodbus_interop_other_codes_client> {b} 17)
  set_tests_properties(omnimodbus.interop_rtu omnimodbus.interop_tcp
    omnimodbus.interop_other_codes_rtu omnimodbus.interop_other_codes_tcp PROPERTIES TIMEOUT 60)

  # Interop against libmodbus, if it is installed. Only the programs libmodbus_* link it (LGPL).
  find_path(OMNIMODBUS_LIBMODBUS_INCLUDE_DIR modbus.h PATH_SUFFIXES modbus)
  find_library(OMNIMODBUS_LIBMODBUS_LIBRARY modbus)
  if(OMNIMODBUS_LIBMODBUS_INCLUDE_DIR AND OMNIMODBUS_LIBMODBUS_LIBRARY)
    message(STATUS "Interop tests: with ${OMNIMODBUS_LIBMODBUS_LIBRARY}")
    foreach(role IN ITEMS client server slave)
      set(target omnimodbus_interop_libmodbus_${role})
      add_executable(${target} interop/libmodbus_${role}.c)
      target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
      target_include_directories(${target} SYSTEM PRIVATE ${OMNIMODBUS_LIBMODBUS_INCLUDE_DIR})
      target_link_libraries(${target} PRIVATE ${OMNIMODBUS_LIBMODBUS_LIBRARY})
    endforeach()
    add_test(NAME omnimodbus.interop_libmodbus_tcp_client
      COMMAND omnimodbus_interop_libmodbus_server $<TARGET_FILE:omnimodbus_interop_client>
        {port})
    add_test(NAME omnimodbus.interop_libmodbus_tcp_server
      COMMAND omnimodbus_interop_server $<TARGET_FILE:omnimodbus_interop_libmodbus_client>
        {port})
    add_test(NAME omnimodbus.interop_libmodbus_rtu_master
      COMMAND omnimodbus_pty_pair $<TARGET_FILE:omnimodbus_interop_libmodbus_slave> {a}
        -- $<TARGET_FILE:omnimodbus_interop_client> {b} 17)
    add_test(NAME omnimodbus.interop_libmodbus_rtu_slave
      COMMAND omnimodbus_pty_pair $<TARGET_FILE:omnimodbus_interop_server> -d {a} 17
        -- $<TARGET_FILE:omnimodbus_interop_libmodbus_client> {b} 17)
    set_tests_properties(omnimodbus.interop_libmodbus_rtu_master
      omnimodbus.interop_libmodbus_rtu_slave
      omnimodbus.interop_libmodbus_tcp_client omnimodbus.interop_libmodbus_tcp_server
      PROPERTIES TIMEOUT 60)
  else()
    message(STATUS "Interop tests: left out, because libmodbus is not installed")
  endif()

  # Interop against pymodbus for the function codes that libmodbus does not serve (FC-7), if the
  # Python on the path has it; pymodbus-requirements.txt says which version.
  find_program(OMNIMODBUS_PYTHON python3)
  set(pymodbus_missing 1)
  if(OMNIMODBUS_PYTHON)
    execute_process(COMMAND ${OMNIMODBUS_PYTHON} -c "import pymodbus.client, serial"
      RESULT_VARIABLE pymodbus_missing OUTPUT_QUIET ERROR_QUIET)
  endif()
  if(pymodbus_missing EQUAL 0)
    message(STATUS "Interop tests: with pymodbus of ${OMNIMODBUS_PYTHON}")
    set(peer ${OMNIMODBUS_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/interop/pymodbus_peer.py)
    add_test(NAME omnimodbus.interop_pymodbus_tcp_client
      COMMAND ${peer} server $<TARGET_FILE:omnimodbus_interop_other_codes_client> {port})
    add_test(NAME omnimodbus.interop_pymodbus_tcp_server
      COMMAND omnimodbus_interop_server ${peer} client {port})
    add_test(NAME omnimodbus.interop_pymodbus_rtu_master
      COMMAND omnimodbus_pty_pair ${peer} server -d {a}
        -- $<TARGET_FILE:omnimodbus_interop_other_codes_client> {b} 17)
    add_test(NAME omnimodbus.interop_pymodbus_rtu_slave
      COMMAND omnimodbus_pty_pair $<TARGET_FILE:omnimodbus_interop_server> -d {a} 17
        -- ${peer} client {b} 17)
    set_tests_properties(omnimodbus.interop_pymodbus_rtu_master
      omnimodbus.interop_pymodbus_rtu_slave
      omnimodbus.interop_pymodbus_tcp_client omnimodbus.interop_pymodbus_tcp_server
      PROPERTIES TIMEOUT 60)
  else()
    message(STATUS "Interop tests: without pymodbus, because python3 does not have it")
  endif()
endif()
