/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Layout pins for the user ABI in both execution states.
 *
 * The vendor modules exist as AArch32 builds (NBD80N32RA-KL-V3,
 * AHB80N04R-MH-V3: 4.19.148 ARMv7) and as AArch64 builds of the same
 * source (NBD80N36RA-KL-V3: 4.19.148 arm64, glibc aarch64 App), so a
 * structure's size and member offsets follow the width of the pointers,
 * longs and size_t in it. One header serves both: a field that is a
 * pointer, long or size_t in the vendor build is a pointer, unsigned
 * long or uintptr_t here, everything else fixed-width, and these
 * macros pin what each width must come to:
 *
 *	NVT_ABI_SIZE(struct foo, 0x18, 0x20);
 *	NVT_ABI_OFFSET(struct foo, buf, 0x8, 0x8);
 *	NVT_ABI_VALUE(FOO_IOC_SET, 0x40184601, 0x40204601);
 *
 * The width is the kernel's (CONFIG_64BIT) or, in user space and in the
 * host tests, the compiler's (__LP64__: an x86-64 host lays these
 * structures out as AArch64 does).
 */
#ifndef _NVT_ABI_H_
#define _NVT_ABI_H_

/* host tests define __KERNEL__ for prototypes, and HOST_TEST */
#if defined(__KERNEL__) && !defined(HOST_TEST)
#include <linux/build_bug.h>
#include <linux/stddef.h>
#else
#include <assert.h>
#include <stddef.h>
#endif

#if defined(CONFIG_64BIT) || defined(__LP64__)
#define NVT_ABI_64		1
#define NVT_ABI(v32, v64)	(v64)
#else
#define NVT_ABI_64		0
#define NVT_ABI(v32, v64)	(v32)
#endif

#define NVT_ABI_SIZE(type, s32, s64) \
	static_assert(sizeof(type) == NVT_ABI(s32, s64), "sizeof(" #type ")")
#define NVT_ABI_OFFSET(type, member, o32, o64) \
	static_assert(offsetof(type, member) == NVT_ABI(o32, o64), \
		      "offsetof(" #type ", " #member ")")
#define NVT_ABI_VALUE(expr, v32, v64) \
	static_assert((expr) == NVT_ABI(v32, v64), #expr)

/*
 * size bytes at physical address pa end at or below 4 GiB, for an engine
 * with 32-bit address registers. pa is pointer-sized in AArch64: the check
 * does not add, so a value near the top of 64 bits cannot wrap past it.
 */
static inline int nvt_pa32_ok(unsigned long long pa, unsigned long long size)
{
	return pa <= 0x100000000ull && size <= 0x100000000ull - pa;
}

#endif /* _NVT_ABI_H_ */
