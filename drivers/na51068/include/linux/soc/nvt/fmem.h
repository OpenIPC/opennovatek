/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103's <linux/soc/nvt/fmem.h> on NA51068, whose 4.9 kernel has the
 * fmem allocator as <mach/fmem.h>: CMA areas only (no allocation from the
 * kernel's pages), and the per-CPU cache sync under another name.
 */
#ifndef _NA51068_SOC_NVT_FMEM_H
#define _NA51068_SOC_NVT_FMEM_H

#include <linux/types.h>
#include <linux/errno.h>
#include <mach/fmem.h>

static inline void fmem_dcache_sync_on(int cpu, void *vaddr, size_t len,
				       enum dma_data_direction dir)
{
	fmem_dcache_sync_by_cpu(vaddr, len, dir, cpu);
}

/* the boards' trees declare the HDAL area as CMA area 0 */
static inline bool fmem_cma_is_valid(unsigned int index)
{
	return index == 0;
}

static inline void *fmem_alloc_from_ker(struct nvt_fmem_mem_info_t *info)
{
	return NULL;
}

static inline int fmem_release_from_ker(void *handle)
{
	return -EINVAL;
}

#endif
