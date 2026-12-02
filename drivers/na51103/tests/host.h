/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Just enough of the kernel's vocabulary for a driver's hardware-independent
 * code to build on the host, plus a small assertion helper.
 */
#ifndef NA51103_TEST_HOST_H
#define NA51103_TEST_HOST_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;

#define HOST_TEST 1

static int test_failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		test_failures++; \
	} \
} while (0)

#define CHECK_EQ(a, b) do { \
	long long _a = (long long)(a), _b = (long long)(b); \
	if (_a != _b) { \
		fprintf(stderr, "%s:%d: %s == %lld, expected %lld\n", \
			__FILE__, __LINE__, #a, _a, _b); \
		test_failures++; \
	} \
} while (0)

#define TEST_DONE() do { \
	if (test_failures) { \
		fprintf(stderr, "%d failure(s)\n", test_failures); \
		return 1; \
	} \
	return 0; \
} while (0)

#endif
