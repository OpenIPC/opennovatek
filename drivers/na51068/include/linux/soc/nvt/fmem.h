/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103's <linux/soc/nvt/fmem.h> on NA51068, whose 4.9 kernel has the
 * fmem allocator as <mach/fmem.h>: CMA areas only (allocation from the
 * kernel's pages is provided here), and the per-CPU cache sync under
 * another name.
 */
#ifndef _NA51068_SOC_NVT_FMEM_H
#define _NA51068_SOC_NVT_FMEM_H

#include <linux/types.h>
#include <linux/errno.h>
#include <linux/dma-mapping.h>
#include <linux/mm.h>
#include <linux/printk.h>
#include <linux/slab.h>
#include <mach/fmem.h>

static inline void fmem_dcache_sync_on(int cpu, void *vaddr, size_t len,
				       enum dma_data_direction dir)
{
	fmem_dcache_sync_by_cpu(vaddr, len, dir, cpu);
}

/*
 * CMA area 0: the SDK's trees declare one for the HDAL; the Xiongmai trees
 * do not, and every fmem_alloc_from_cma() fails ("This cma area 0 can't
 * be used"). The first call tries one page and remembers the answer, so
 * kwrap's contiguous allocations go to fmem_alloc_from_ker() below when
 * there is no area. (Only kwrap's vos_cpu.c includes this.)
 */
static int na51068_cma0 = -1;

static inline bool fmem_cma_is_valid(unsigned int index)
{
	if (index)
		return false;
	if (na51068_cma0 < 0) {
		struct nvt_fmem_mem_info_t info = {
			.type = NVT_FMEM_ALLOC_NONCACHE, .size = PAGE_SIZE,
		};
		void *h = fmem_alloc_from_cma(&info, 0);

		if (h)
			fmem_release_from_cma(h, 0);
		/*
		 * Callers that probe at the same time all take the first answer:
		 * a release must go to the allocator its buffer came from.
		 */
		if (cmpxchg(&na51068_cma0, -1, !!h) == -1 && !h)
			pr_info("kwrap: no CMA area 0, contiguous memory from the DMA allocator\n");
	}
	return READ_ONCE(na51068_cma0);
}

/*
 * The 4.9 kernel has no fmem_alloc_from_ker(): the DMA allocator (coherent,
 * so uncached whatever type was asked; the callers' cache syncs are then
 * no-ops) behind a handle of our own.
 */
#define NA51068_FMEM_KER_MAGIC	0x6b65726eu	/* "kern" */
struct na51068_fmem_ker {
	unsigned int magic;
	struct device *dev;
	size_t size;
	void *vaddr;
	dma_addr_t dma;
};

static inline void *fmem_alloc_from_ker(struct nvt_fmem_mem_info_t *info)
{
	struct na51068_fmem_ker *k;

	if (!info || !info->size)
		return NULL;
	k = kzalloc(sizeof(*k), GFP_KERNEL);
	if (!k)
		return NULL;
	k->dev = info->dev;
	k->size = PAGE_ALIGN(info->size);
	k->vaddr = dma_alloc_coherent(info->dev, k->size, &k->dma, GFP_KERNEL | __GFP_NOWARN);
	if (!k->vaddr) {
		kfree(k);
		return NULL;
	}
	k->magic = NA51068_FMEM_KER_MAGIC;
	info->vaddr = k->vaddr;
	info->paddr = k->dma;
	info->pages = NULL;
	info->page_count = k->size >> PAGE_SHIFT;
	return k;
}

static inline int fmem_release_from_ker(void *handle)
{
	struct na51068_fmem_ker *k = handle;

	if (!k || k->magic != NA51068_FMEM_KER_MAGIC)
		return -EINVAL;
	k->magic = 0;
	dma_free_coherent(k->dev, k->size, k->vaddr, k->dma);
	kfree(k);
	return 0;
}

#endif
