/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Numbers of more than one register, and single bits; the header states the orders.
 */
#include <omnimodbus/convert.h>

#include <string.h>

/* The float functions copy 32 bits, so a build with another size of float must stop here. */
typedef char float_must_have_32_bits[sizeof(float) == sizeof(uint32_t) ? 1 : -1];

static bool low_register_first(enum omnimodbus_order order)
{
	return order == OMNIMODBUS_ORDER_CDAB || order == OMNIMODBUS_ORDER_DCBA;
}

static uint16_t order_bytes(uint16_t value, enum omnimodbus_order order)
{
	if (order == OMNIMODBUS_ORDER_BADC || order == OMNIMODBUS_ORDER_DCBA) {
		return (uint16_t)((value << 8) | (value >> 8));
	}
	return value;
}

/* The number in count registers. */
static uint64_t get_number(const uint16_t *registers, size_t count, enum omnimodbus_order order)
{
	uint64_t value = 0U;

	for (size_t i = 0U; i < count; i++) {
		size_t from = low_register_first(order) ? count - 1U - i : i;

		value = (value << 16) | order_bytes(registers[from], order);
	}
	return value;
}

static void set_number(uint16_t *registers, size_t count, uint64_t value,
		       enum omnimodbus_order order)
{
	/* From the lowest 16 bits up. */
	for (size_t i = 0U; i < count; i++) {
		size_t to = low_register_first(order) ? i : count - 1U - i;

		registers[to] = order_bytes((uint16_t)value, order);
		value >>= 16;
	}
}

uint32_t omnimodbus_get_uint32(const uint16_t *registers, enum omnimodbus_order order)
{
	return (uint32_t)get_number(registers, 2U, order);
}

void omnimodbus_set_uint32(uint16_t *registers, uint32_t value, enum omnimodbus_order order)
{
	set_number(registers, 2U, value, order);
}

uint64_t omnimodbus_get_uint64(const uint16_t *registers, enum omnimodbus_order order)
{
	return get_number(registers, 4U, order);
}

void omnimodbus_set_uint64(uint16_t *registers, uint64_t value, enum omnimodbus_order order)
{
	set_number(registers, 4U, value, order);
}

float omnimodbus_get_float(const uint16_t *registers, enum omnimodbus_order order)
{
	uint32_t bits = omnimodbus_get_uint32(registers, order);
	float value;

	memcpy(&value, &bits, sizeof(value));
	return value;
}

void omnimodbus_set_float(uint16_t *registers, float value, enum omnimodbus_order order)
{
	uint32_t bits;

	memcpy(&bits, &value, sizeof(bits));
	omnimodbus_set_uint32(registers, bits, order);
}

bool omnimodbus_get_bit(const uint8_t *bits, size_t index)
{
	return (((unsigned int)bits[index / 8U] >> (index % 8U)) & 1U) != 0U;
}

void omnimodbus_set_bit(uint8_t *bits, size_t index, bool value)
{
	uint8_t mask = (uint8_t)(1U << (index % 8U));

	if (value) {
		bits[index / 8U] |= mask;
	} else {
		bits[index / 8U] &= (uint8_t)~mask;
	}
}
