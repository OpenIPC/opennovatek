/* SPDX-License-Identifier: GPL-2.0 */
/* Compiler helpers and the BSP identifier used by HDAL sources. */
#ifndef _VOS_PLATFORM_H_
#define _VOS_PLATFORM_H_

#define _ALIGNED(x)	__attribute__((aligned(x)))
#define _PACKED_BEGIN
#define _PACKED_END	__attribute__((packed))
#define _INLINE		static inline
#define _ASM_NOP	__asm__("nop");
#define _SECTION(sec)

/* NA51103 shares the NA51068 (DVR line) HDAL code base. */
#if !defined(_BSP_NA51000_) && !defined(_BSP_NA51055_) && !defined(_BSP_NA51068_)
#define _BSP_NA51068_
#endif

#define _TODO	0

#endif /* _VOS_PLATFORM_H_ */
