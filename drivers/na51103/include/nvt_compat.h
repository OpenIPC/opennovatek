/* SPDX-License-Identifier: GPL-2.0 */
/*
 * 32-bit callers on the AArch64 kernel (CONFIG_COMPAT).
 *
 * OpenIPC runs 32-bit user space (ARMv7 HDAL libraries and Apps) on the
 * AArch64 NA51103 kernel, next to the stock 64-bit App. Every device
 * therefore answers both: the native handler takes the AArch64 numbers
 * and layouts, the compat handler the AArch32 ones (the same numbers and
 * layouts the AArch32 build of the module uses, pinned with
 * NVT_ABI_*(..., s32, ...)).
 *
 *  - A command whose argument is laid out alike in both widths needs no
 *    translation: NVT_COMPAT_PTR_IOCTL (compat_ptr_ioctl) passes it on.
 *  - Otherwise the compat handler copies the AArch32 structure in
 *    (struct foo32: compat_ulong_t / compat_uptr_t where the native one
 *    has unsigned long / pointers; u64 is 8-aligned on both ARM ABIs),
 *    converts it, runs the native code, converts the result back. User
 *    pointers inside a compat structure go through compat_ptr().
 *
 * NVT_COMPAT_SIZE(struct foo32, s32) pins a compat structure to the
 * AArch32 size; it is checked only where the compat code is built.
 * In the AArch32 kernel and on the host all of this compiles away.
 */
#ifndef _NVT_COMPAT_H_
#define _NVT_COMPAT_H_

#if defined(__KERNEL__) && defined(CONFIG_COMPAT)
#include <linux/build_bug.h>
#include <linux/compat.h>
#include <linux/fs.h>

#define NVT_HAVE_COMPAT		1
#define NVT_COMPAT_PTR_IOCTL	.compat_ioctl = compat_ptr_ioctl,
#define NVT_COMPAT_IOCTL(fn)	.compat_ioctl = (fn),
#define NVT_COMPAT_SIZE(type, s32) \
	static_assert(sizeof(type) == (s32), "sizeof(" #type ") (AArch32 caller)")
#define NVT_COMPAT_OFFSET(type, member, o32) \
	static_assert(offsetof(type, member) == (o32), \
		      "offsetof(" #type ", " #member ") (AArch32 caller)")
#else
#define NVT_HAVE_COMPAT		0
#define NVT_COMPAT_PTR_IOCTL
#define NVT_COMPAT_IOCTL(fn)
#define NVT_COMPAT_SIZE(type, s32)
#define NVT_COMPAT_OFFSET(type, member, o32)
#endif

#endif /* _NVT_COMPAT_H_ */
