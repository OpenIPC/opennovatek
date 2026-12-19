// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103, plus NA51089's names for the contiguous memory calls
 * (vos_mem_init_cma_info/alloc_from_cma/release_from_cma: CMA area 0).
 */
#include "../../na51103/kwrap/vos_cpu.c"

int vos_mem_init_cma_info(struct vos_mem_cma_info_t *p_info, VOS_MEM_CMA_TYPE type, UINT32 size)
{
	return vos_mem_init_info(p_info, type, size, NULL);
}
EXPORT_SYMBOL(vos_mem_init_cma_info);

VOS_MEM_CMA_HDL vos_mem_alloc_from_cma(struct vos_mem_cma_info_t *p_info)
{
	return vos_mem_alloc_cma(p_info, 0);
}
EXPORT_SYMBOL(vos_mem_alloc_from_cma);

int vos_mem_release_from_cma(VOS_MEM_CMA_HDL cma_hdl)
{
	return vos_mem_release_cma(cma_hdl, 0);
}
EXPORT_SYMBOL(vos_mem_release_from_cma);
