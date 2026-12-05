/* SPDX-License-Identifier: GPL-2.0 */
/* VOS cache maintenance and address translation (backed by the kernel's fmem). */
#ifndef _VOS_CPU_H_
#define _VOS_CPU_H_

#include <kwrap/nvt_type.h>

/* an address: 32 bits in the AArch32 build, unsigned long in AArch64 */
#if VOS_LEGACY_ARCH32
typedef UINT32 VOS_ADDR;
#else
typedef ULONG VOS_ADDR;
#endif

#define VOS_ADDR_INVALID	((VOS_ADDR)-1)
#define VOS_ALIGN_BYTES		64
#define VOS_IS_ALIGNED(x)	(0 == ((x) & (VOS_ALIGN_BYTES - 1)))

typedef enum _VOS_DMA_DIRECTION {
	VOS_DMA_BIDIRECTIONAL = 0,		/* clean + invalidate */
	VOS_DMA_TO_DEVICE = 1,			/* clean */
	VOS_DMA_FROM_DEVICE = 2,		/* invalidate */
	VOS_DMA_NONE = 3,
	VOS_DMA_BIDIRECTIONAL_NON_ALIGN = 4,	/* as above, alignment not checked */
	VOS_DMA_TO_DEVICE_NON_ALIGN = 5,
	VOS_DMA_FROM_DEVICE_NON_ALIGN = 6,
} VOS_DMA_DIRECTION;

/* kernel or user virtual address -> physical, VOS_ADDR_INVALID on failure */
VOS_ADDR vos_cpu_get_phy_addr(VOS_ADDR vaddr);
void vos_cpu_dcache_sync(VOS_ADDR vaddr, UINT32 len, VOS_DMA_DIRECTION dir);
/* video buffers: the kernel may skip the operation by policy (fmem) */
void vos_cpu_dcache_sync_vb(VOS_ADDR vaddr, UINT32 len, VOS_DMA_DIRECTION dir);
/* the same, executed on CPU cache_op_cpu_id; 0 or -1 */
int vos_cpu_dcache_sync_by_cpu(VOS_ADDR vaddr, UINT32 len, VOS_DMA_DIRECTION dir, UINT cache_op_cpu_id);

#endif /* _VOS_CPU_H_ */
