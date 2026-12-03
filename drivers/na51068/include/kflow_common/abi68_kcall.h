/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The NA51068 ABI fronts (vpd, gs, ms) convert a user structure into the
 * NA51103 layout in kernel memory and hand that to the shared ioctl
 * handler, which takes a user pointer: ABI68_KCALL() runs the handler with
 * the address limit raised so that its copy_{from,to}_user() reach the
 * kernel buffer. Pointers inside the structures still name user memory,
 * which copy_*_user() reaches as before (Linux 4.9 on ARMv7 without
 * CPU_USE_DOMAINS: plain loads and stores, PAN opened per access).
 */
#ifndef _KFLOW_COMMON_ABI68_KCALL_H_
#define _KFLOW_COMMON_ABI68_KCALL_H_

#include <linux/uaccess.h>

#define ABI68_KCALL(expr) ({				\
	mm_segment_t __abi68_fs = get_fs();		\
	long __abi68_r;					\
	set_fs(KERNEL_DS);				\
	__abi68_r = (expr);				\
	set_fs(__abi68_fs);				\
	__abi68_r;					\
})

#endif
