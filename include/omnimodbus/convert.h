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
#ifndef OMB_CONVERT_H_
#define OMB_CONVERT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The order of the bytes on the line, where A is the highest byte of the number. Two choices make
 * the four orders: which register comes first, and which byte of each register. For 64 bits, they
 * apply to all four registers. */
enum omb_byte_order {
	OMB_ORDER_ABCD, /* 64 bits: ABCDEFGH. High register first. */
	OMB_ORDER_BADC, /* 64 bits: BADCFEHG. High register first, the bytes of each swapped. */
	OMB_ORDER_CDAB, /* 64 bits: GHEFCDAB. Low register first. */
	OMB_ORDER_DCBA, /* 64 bits: HGFEDCBA. Low register first, the bytes of each swapped. */
};

/**
 * @brief Gets an unsigned 32-bit number from two registers.
 *
 * For a signed number, convert the value: (int32_t)omb_get_uint32(...), and pass
 * (uint32_t)value to omb_set_uint32().
 *
 * @param registers  The two registers.
 * @param order      The byte order that the manual of the device names.
 * @return The number.
 */
uint32_t omb_get_uint32(const uint16_t *registers, enum omb_byte_order order);

/**
 * @brief Puts an unsigned 32-bit number into two registers.
 *
 * For a signed number, convert the value: (int32_t)omb_get_uint32(...), and pass
 * (uint32_t)value to omb_set_uint32().
 *
 * @param registers  Gets the two registers.
 * @param value      The number.
 * @param order      The byte order that the manual of the device names.
 */
void omb_set_uint32(uint16_t *registers, uint32_t value, enum omb_byte_order order);

/**
 * @brief Gets an unsigned 64-bit number from four registers.
 *
 * Signed numbers as for 32 bits, with int64_t.
 *
 * @param registers  The four registers.
 * @param order      The byte order that the manual of the device names.
 * @return The number.
 */
uint64_t omb_get_uint64(const uint16_t *registers, enum omb_byte_order order);

/**
 * @brief Puts an unsigned 64-bit number into four registers.
 *
 * Signed numbers as for 32 bits, with int64_t.
 *
 * @param registers  Gets the four registers.
 * @param value      The number.
 * @param order      The byte order that the manual of the device names.
 */
void omb_set_uint64(uint16_t *registers, uint64_t value, enum omb_byte_order order);

/**
 * @brief Gets a number in the 32-bit format of IEEE 754 (float) from two registers.
 *
 * @param registers  The two registers.
 * @param order      The byte order that the manual of the device names.
 * @return The number.
 */
float omb_get_float(const uint16_t *registers, enum omb_byte_order order);

/**
 * @brief Puts a number in the 32-bit format of IEEE 754 (float) into two registers.
 *
 * @param registers  Gets the two registers.
 * @param value      The number.
 * @param order      The byte order that the manual of the device names.
 */
void omb_set_float(uint16_t *registers, float value, enum omb_byte_order order);

/**
 * @brief Gets one bit of the bits of coils or discrete inputs.
 *
 * Eight bits are in a byte, the lowest address in bit 0 of the first byte, as the calls for coils and
 * discrete inputs use them.
 *
 * @param bits   The bits.
 * @param index  Counts from the first of them.
 * @return The bit.
 */
bool omb_get_bit(const uint8_t *bits, size_t index);

/**
 * @brief Sets one bit; the layout is that of omb_get_bit().
 *
 * @param bits   The bits.
 * @param index  Counts from the first of them.
 * @param value  The new value.
 */
void omb_set_bit(uint8_t *bits, size_t index, bool value);

#ifdef __cplusplus
}
#endif

#endif /* OMB_CONVERT_H_ */
