/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VOS physically contiguous memory (backed by the kernel's fmem allocator).
 *
 *	struct vos_mem_info_t info;
 *	VOS_MEM_HDL h;
 *
 *	vos_mem_init_info(&info, VOS_MEM_TYPE_CACHE, size, NULL);
 *	h = vos_mem_alloc_contiguous(&info);	(fills info.paddr/vaddr)
 *	...
 *	vos_mem_release_contiguous(h);
 */
#ifndef _VOS_MEM_H_
#define _VOS_MEM_H_

#include <kwrap/nvt_type.h>

/* names used by older (NA51068) sources */
#define vos_mem_alloc_from_cma(a)		vos_mem_alloc_contiguous(a)
#define vos_mem_release_from_cma(a)		vos_mem_release_contiguous(a)
#define vos_mem_init_cma_info(a, b, c)		vos_mem_init_info(a, b, c, NULL)
#define vos_mem_cma_info_t			vos_mem_info_t
#define VOS_MEM_CMA_TYPE			VOS_MEM_TYPE
#define VOS_MEM_CMA_TYPE_CACHE			VOS_MEM_TYPE_CACHE
#define VOS_MEM_CMA_TYPE_NONCACHE		VOS_MEM_TYPE_NONCACHE
#define VOS_MEM_CMA_TYPE_BUFFER			VOS_MEM_TYPE_BUFFER
#define VOS_MEM_CMA_HDL				VOS_MEM_HDL

typedef void *VOS_MEM_HDL;

typedef enum _VOS_MEM_TYPE {
	VOS_MEM_TYPE_CACHE = 1,		/* cacheable */
	VOS_MEM_TYPE_NONCACHE,		/* coherent */
	VOS_MEM_TYPE_BUFFER,		/* write-combine */
} VOS_MEM_TYPE;

/* Same layout as the kernel's struct nvt_fmem_mem_info_t (either width). */
struct vos_mem_info_t {
	VOS_MEM_TYPE	type;
	ULONG		reserved1;	/* struct device *, may be 0 */
	ULONG		paddr;		/* out: physical address */
	ULONG		reserved2;
	ULONG		reserved3;
	ULONG		vaddr;		/* out: kernel virtual address */
	ULONG		size;
};

/* 0, or -1 if p_info is NULL */
int vos_mem_init_info(struct vos_mem_info_t *p_info, VOS_MEM_TYPE type, UINT32 size, void *dev);
/* allocate from CMA area <index>; NULL on failure */
VOS_MEM_HDL vos_mem_alloc_cma(struct vos_mem_info_t *p_info, unsigned int index);
int vos_mem_release_cma(VOS_MEM_HDL cma_hdl, unsigned int index);
/* CMA area 0 when the kernel has one, else the kernel page allocator */
VOS_MEM_HDL vos_mem_alloc_contiguous(struct vos_mem_info_t *p_info);
int vos_mem_release_contiguous(VOS_MEM_HDL p_hdl);

#endif /* _VOS_MEM_H_ */
