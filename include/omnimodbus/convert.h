/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Numbers of more than one register, and single bits.
 *
 * Modbus defines registers of 16 bits and nothing larger, so each device chooses the order in which
 * it spreads a larger number over its registers; its manual names the order. The registers here are
 * those of the other calls of this library, in the byte order of the CPU. Everything works in the
 * same way on little-endian and big-endian CPUs.
 *
 * Nothing here blocks, allocates or keeps state.
 */
#ifndef OMNIMODBUS_CONVERT_H_
#define OMNIMODBUS_CONVERT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The order of the bytes on the line, where A is the highest byte of the number. Two choices make
 * the four orders: which register comes first, and which byte of each register. For 64 bits, they
 * apply to all four registers. */
enum omnimodbus_order {
	OMNIMODBUS_ORDER_ABCD, /* 64 bits: ABCDEFGH. High register first. */
	OMNIMODBUS_ORDER_BADC, /* 64 bits: BADCFEHG. High register first, the bytes of each
	                        * swapped. */
	OMNIMODBUS_ORDER_CDAB, /* 64 bits: GHEFCDAB. Low register first. */
	OMNIMODBUS_ORDER_DCBA, /* 64 bits: HGFEDCBA. Low register first, the bytes of each
	                        * swapped. */
};

/* Two registers. For a signed number, convert the value: (int32_t)omnimodbus_get_uint32(...), and
 * pass (uint32_t)value to omnimodbus_set_uint32(). */
uint32_t omnimodbus_get_uint32(const uint16_t *registers, enum omnimodbus_order order);
void omnimodbus_set_uint32(uint16_t *registers, uint32_t value, enum omnimodbus_order order);

/* Four registers. Signed numbers as above, with int64_t. */
uint64_t omnimodbus_get_uint64(const uint16_t *registers, enum omnimodbus_order order);
void omnimodbus_set_uint64(uint16_t *registers, uint64_t value, enum omnimodbus_order order);

/* Two registers with a number in the 32-bit format of IEEE 754. */
float omnimodbus_get_float(const uint16_t *registers, enum omnimodbus_order order);
void omnimodbus_set_float(uint16_t *registers, float value, enum omnimodbus_order order);

/* Bits as the calls for coils and discrete inputs use them: eight in a byte, the lowest address in
 * bit 0 of the first byte. The index counts from the first of them. */
bool omnimodbus_get_bit(const uint8_t *bits, size_t index);
void omnimodbus_set_bit(uint8_t *bits, size_t index, bool value);

#ifdef __cplusplus
}
#endif

#endif /* OMNIMODBUS_CONVERT_H_ */
