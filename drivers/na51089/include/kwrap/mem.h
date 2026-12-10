/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VOS physically contiguous memory, NA51089 flavour.
 *
 * NA51089's kwrap exports vos_mem_init_cma_info(), vos_mem_alloc_from_cma()
 * and vos_mem_release_from_cma() (CMA area 0 of the kernel's fmem); the
 * NA51103 names are exported as well, so modules shared with NA51103 link.
 * struct vos_mem_cma_info_t and struct vos_mem_info_t are one layout, that
 * of the kernel's struct nvt_fmem_mem_info_t.
 */
#ifndef _VOS_MEM_H_
#define _VOS_MEM_H_

#include <kwrap/nvt_type.h>

typedef void *VOS_MEM_HDL;
typedef void *VOS_MEM_CMA_HDL;

typedef enum _VOS_MEM_TYPE {
	VOS_MEM_TYPE_CACHE = 1,		/* cacheable */
	VOS_MEM_TYPE_NONCACHE,		/* coherent */
	VOS_MEM_TYPE_BUFFER,		/* write-combine */
} VOS_MEM_TYPE;

#define VOS_MEM_CMA_TYPE		VOS_MEM_TYPE
#define VOS_MEM_CMA_TYPE_CACHE		VOS_MEM_TYPE_CACHE
#define VOS_MEM_CMA_TYPE_NONCACHE	VOS_MEM_TYPE_NONCACHE
#define VOS_MEM_CMA_TYPE_BUFFER		VOS_MEM_TYPE_BUFFER

struct vos_mem_info_t {
	VOS_MEM_TYPE	type;
	ULONG		reserved1;	/* struct device *, may be 0 */
	ULONG		paddr;		/* out: physical address */
	ULONG		reserved2;
	ULONG		reserved3;
	ULONG		vaddr;		/* out: kernel virtual address */
	ULONG		size;
};
#define vos_mem_cma_info_t		vos_mem_info_t

/* NA51089 interface: CMA area 0 */
int vos_mem_init_cma_info(struct vos_mem_cma_info_t *p_info, VOS_MEM_CMA_TYPE type, UINT32 size);
VOS_MEM_CMA_HDL vos_mem_alloc_from_cma(struct vos_mem_cma_info_t *p_info);
int vos_mem_release_from_cma(VOS_MEM_CMA_HDL cma_hdl);

/* NA51103 interface */
int vos_mem_init_info(struct vos_mem_info_t *p_info, VOS_MEM_TYPE type, UINT32 size, void *dev);
VOS_MEM_HDL vos_mem_alloc_cma(struct vos_mem_info_t *p_info, unsigned int index);
int vos_mem_release_cma(VOS_MEM_HDL cma_hdl, unsigned int index);
VOS_MEM_HDL vos_mem_alloc_contiguous(struct vos_mem_info_t *p_info);
int vos_mem_release_contiguous(VOS_MEM_HDL p_hdl);

#endif /* _VOS_MEM_H_ */
