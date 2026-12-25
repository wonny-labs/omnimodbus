/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Runs a fuzz target without a fuzzer: with the files that are named on the command line, such as a
 * crash that a fuzzer saved, or else with a fixed row of pseudo-random inputs.
 */
#include "fuzz.h"
#include <stdbool.h>

#define INPUTS     30000U
#define INPUT_SIZE 700U

static uint32_t random_state = 0x2545F491U;

/* Xorshift. */
static uint32_t next_random(void)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 17;
	random_state ^= random_state << 5;
	return random_state;
}

/* Half of the inputs have mostly small bytes, which are more often a valid length or code. */
static void run_random_input(void)
{
	static uint8_t input[INPUT_SIZE];
	size_t size = next_random() % (next_random() % 2U == 0U ? 24U : INPUT_SIZE);
	bool small = next_random() % 2U == 0U;

	for (size_t i = 0U; i < size; i++) {
		uint32_t value = next_random();

		input[i] = (uint8_t)(small && value % 8U != 0U ? (value >> 8) % 8U : value >> 8);
	}
	(void)LLVMFuzzerTestOneInput(input, size);
}

static void run_file(const char *name)
{
	static uint8_t input[65536];
	FILE *file = fopen(name, "rb");
	size_t size;

	if (file == NULL) {
		perror(name);
		exit(2);
	}
	size = fread(input, 1, sizeof(input), file);
	(void)fclose(file);
	(void)LLVMFuzzerTestOneInput(input, size);
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		run_file(argv[i]);
	}
	for (unsigned int i = 0U; argc == 1 && i < INPUTS; i++) {
		run_random_input();
	}
	printf("%u inputs without a finding\n", argc == 1 ? INPUTS : (unsigned int)argc - 1U);
	return 0;
}
