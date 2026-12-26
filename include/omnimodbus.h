/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The whole library with one include. It chooses the headers by the system only: tcp.h on a POSIX
 * system, and on Zephyr with CONFIG_OMNIMODBUS_TCP; serial_linux.h on a POSIX system other than
 * Zephyr, and serial_zephyr.h on Zephyr with CONFIG_OMNIMODBUS_SERIAL; client.h and server.h always,
 * on Zephyr with their Kconfig options. A CMake build that leaves a part out still declares it here,
 * so it fails at link time, and only if the part is used.
 */
#ifndef OMNIMODBUS_H_
#define OMNIMODBUS_H_

#include <omnimodbus/convert.h>
#include <omnimodbus/pdu.h>
#include <omnimodbus/rtu_frame.h>
#include <omnimodbus/tcp_frame.h>
#include <omnimodbus/transport.h>
#include <omnimodbus/version.h>

#if !defined(__ZEPHYR__) || defined(CONFIG_OMNIMODBUS_CLIENT)
#include <omnimodbus/client.h>
#endif

#if !defined(__ZEPHYR__) || defined(CONFIG_OMNIMODBUS_SERVER)
#include <omnimodbus/server.h>
#endif

#ifdef __ZEPHYR__
#ifdef CONFIG_OMNIMODBUS_SERIAL
#include <omnimodbus/serial_zephyr.h>
#endif
#ifdef CONFIG_OMNIMODBUS_TCP
#include <omnimodbus/tcp.h>
#endif
#elif defined(__unix__) || defined(__APPLE__)
#include <omnimodbus/serial_linux.h>
#include <omnimodbus/tcp.h>
#endif

#endif /* OMNIMODBUS_H_ */
