/* SPDX-License-Identifier: GPL-2.0 */
/*
 * audcodec: the only environment the core needs. In the kernel the types,
 * memset/memcpy and the error numbers come from the kernel headers; on the
 * host from the C library headers (nothing else of libc is used).
 */
#ifndef _AC_TYPES_H_
#define _AC_TYPES_H_

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/string.h>
#include <linux/errno.h>
#else
#include <stdint.h>
#include <string.h>
#include <errno.h>
typedef int8_t s8;
typedef uint8_t u8;
typedef int16_t s16;
typedef uint16_t u16;
typedef int32_t s32;
typedef uint32_t u32;
typedef int64_t s64;
typedef uint64_t u64;
#endif

#endif /* _AC_TYPES_H_ */
