/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The version in version.h: its numbers and its text agree, and the text is the version that CMake
 * has, OMNIMODBUS_TEST_VERSION.
 */
#include <omnimodbus.h>

#include "check.h"

static void the_header_has_the_version_of_cmake(void)
{
	CHECK(strcmp(OMNIMODBUS_VERSION_STRING, OMNIMODBUS_TEST_VERSION) == 0);
}

static void the_text_starts_with_the_numbers(void)
{
	char numbers[32];
	size_t length;

	(void)snprintf(numbers, sizeof(numbers), "%d.%d.%d", OMNIMODBUS_VERSION_MAJOR,
		       OMNIMODBUS_VERSION_MINOR, OMNIMODBUS_VERSION_PATCH);
	length = strlen(numbers);
	CHECK(strncmp(OMNIMODBUS_VERSION_STRING, numbers, length) == 0);
	/* Semantic Versioning: a pre-release such as "alpha" follows after a hyphen. */
	CHECK(OMNIMODBUS_VERSION_STRING[length] == '\0' ||
	      OMNIMODBUS_VERSION_STRING[length] == '-');
}

/* An application compares the numbers in the preprocessor. */
#if OMNIMODBUS_VERSION_MAJOR == 0 && OMNIMODBUS_VERSION_MINOR < 1
#error "the version is older than the first one"
#endif

int main(void)
{
	RUN(the_header_has_the_version_of_cmake);
	RUN(the_text_starts_with_the_numbers);
	return check_result();
}
