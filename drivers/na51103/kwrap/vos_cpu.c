// SPDX-License-Identifier: GPL-2.0
/* VOS cache maintenance, address translation and contiguous memory (fmem). */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/cpumask.h>
#include <linux/dma-direction.h>
#include <linux/soc/nvt/fmem.h>
#include <kwrap/cpu.h>
#include <kwrap/mem.h>
#include "kwrap_internal.h"

VOS_ADDR vos_cpu_get_phy_addr(VOS_ADDR vaddr)
{
	phys_addr_t pa = fmem_lookup_pa(vaddr);

	if (pa == (phys_addr_t)-1) {
		vos_err(rtos_cpu_debug_level, "no physical address for 0x%08lx\n", (unsigned long)vaddr);
		return VOS_ADDR_INVALID;
	}
	return pa;
}
EXPORT_SYMBOL(vos_cpu_get_phy_addr);

/* VOS directions 4..6 are 0..2 without the alignment check */
static bool vos_dir(VOS_DMA_DIRECTION dir, enum dma_data_direction *out)
{
	unsigned int d = dir;

	if (d > VOS_DMA_FROM_DEVICE_NON_ALIGN) {
		vos_err(rtos_cpu_debug_level, "invalid direction %u\n", d);
		return false;
	}
	if (d >= VOS_DMA_BIDIRECTIONAL_NON_ALIGN)
		d -= VOS_DMA_BIDIRECTIONAL_NON_ALIGN;
	*out = (enum dma_data_direction)d;
	return true;
}

void vos_cpu_dcache_sync(VOS_ADDR vaddr, UINT32 len, VOS_DMA_DIRECTION dir)
{
	enum dma_data_direction d;

	if (vos_dir(dir, &d))
		fmem_dcache_sync((void *)vaddr, len, d);
}
EXPORT_SYMBOL(vos_cpu_dcache_sync);

void vos_cpu_dcache_sync_vb(VOS_ADDR vaddr, UINT32 len, VOS_DMA_DIRECTION dir)
{
	enum dma_data_direction d;

	if (vos_dir(dir, &d))
		fmem_dcache_sync_vb((void *)vaddr, len, d);
}
EXPORT_SYMBOL(vos_cpu_dcache_sync_vb);

int vos_cpu_dcache_sync_by_cpu(VOS_ADDR vaddr, UINT32 len, VOS_DMA_DIRECTION dir, UINT cache_op_cpu_id)
{
	enum dma_data_direction d;

	if (!vos_dir(dir, &d))
		return -1;
	if (cache_op_cpu_id >= nr_cpu_ids || !cpu_online(cache_op_cpu_id)) {
		vos_err(rtos_cpu_debug_level, "cpu %u is not online\n", cache_op_cpu_id);
		return -1;
	}
	fmem_dcache_sync_on(cache_op_cpu_id, (void *)vaddr, len, d);
	return 0;
}
EXPORT_SYMBOL(vos_cpu_dcache_sync_by_cpu);

/* ---- contiguous memory ---------------------------------------------------- */

static struct nvt_fmem_mem_info_t *fmem_info(struct vos_mem_info_t *p)
{
	BUILD_BUG_ON(sizeof(struct vos_mem_info_t) != sizeof(struct nvt_fmem_mem_info_t));
	BUILD_BUG_ON(offsetof(struct vos_mem_info_t, reserved1) != offsetof(struct nvt_fmem_mem_info_t, dev));
	BUILD_BUG_ON(offsetof(struct vos_mem_info_t, paddr) != offsetof(struct nvt_fmem_mem_info_t, paddr));
	BUILD_BUG_ON(offsetof(struct vos_mem_info_t, vaddr) != offsetof(struct nvt_fmem_mem_info_t, vaddr));
	BUILD_BUG_ON(offsetof(struct vos_mem_info_t, size) != offsetof(struct nvt_fmem_mem_info_t, size));
	return (struct nvt_fmem_mem_info_t *)p;
}

int vos_mem_init_info(struct vos_mem_info_t *p_info, VOS_MEM_TYPE type, UINT32 size, void *dev)
{
	if (!p_info) {
		vos_err(rtos_mem_debug_level, "p_info is NULL\n");
		return -1;
	}
	p_info->type = type;
	p_info->reserved1 = (ULONG)dev;
	p_info->size = size;
	return 0;
}
EXPORT_SYMBOL(vos_mem_init_info);

static bool mem_info_ok(struct vos_mem_info_t *p)
{
	if (!p) {
		vos_err(rtos_mem_debug_level, "p_info is NULL\n");
		return false;
	}
	if (!p->size) {
		vos_err(rtos_mem_debug_level, "size is 0\n");
		return false;
	}
	return true;
}

VOS_MEM_HDL vos_mem_alloc_cma(struct vos_mem_info_t *p_info, unsigned int index)
{
	void *h;

	if (!mem_info_ok(p_info))
		return NULL;
	h = fmem_alloc_from_cma(fmem_info(p_info), index);
	if (!h)
		vos_err(rtos_mem_debug_level, "cma %u: no 0x%lx bytes\n", index, p_info->size);
	return h;
}
EXPORT_SYMBOL(vos_mem_alloc_cma);

int vos_mem_release_cma(VOS_MEM_HDL cma_hdl, unsigned int index)
{
	int ret;

	if (!cma_hdl) {
		vos_err(rtos_mem_debug_level, "NULL handle\n");
		return -1;
	}
	ret = fmem_release_from_cma(cma_hdl, index);
	if (ret)
		vos_err(rtos_mem_debug_level, "cma %u: release failed %d\n", index, ret);
	return ret;
}
EXPORT_SYMBOL(vos_mem_release_cma);

VOS_MEM_HDL vos_mem_alloc_contiguous(struct vos_mem_info_t *p_info)
{
	void *h;

	if (!mem_info_ok(p_info))
		return NULL;
	if (fmem_cma_is_valid(0))
		h = fmem_alloc_from_cma(fmem_info(p_info), 0);
	else
		h = fmem_alloc_from_ker(fmem_info(p_info));
	if (!h)
		vos_err(rtos_mem_debug_level, "no 0x%lx contiguous bytes\n", p_info->size);
	return h;
}
EXPORT_SYMBOL(vos_mem_alloc_contiguous);

int vos_mem_release_contiguous(VOS_MEM_HDL p_hdl)
{
	int ret;

	if (!p_hdl) {
		vos_err(rtos_mem_debug_level, "NULL handle\n");
		return -1;
	}
	if (fmem_cma_is_valid(0))
		ret = fmem_release_from_cma(p_hdl, 0);
	else
		ret = fmem_release_from_ker(p_hdl);
	if (ret)
		vos_err(rtos_mem_debug_level, "release failed %d\n", ret);
	return ret;
}
EXPORT_SYMBOL(vos_mem_release_contiguous);
