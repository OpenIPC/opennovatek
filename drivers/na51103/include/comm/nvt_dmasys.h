/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_nvt_dmasys: memcpy/memset by DMA (the HWCOPY engine) on physical
 * addresses, for kernel users (nvtmem_dma_*) and for user space through
 * /dev/dma_util. Same names and layouts as the HDAL SDK's <comm/nvtdma.h>
 * and <comm/dma_util.h>.
 */
#ifndef _COMM_NVT_DMASYS_H_
#define _COMM_NVT_DMASYS_H_

#if defined(__KERNEL__)
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <sys/ioctl.h>
#endif

/*
 * /dev/dma_util (misc device). The addresses are unsigned long: 24 bytes
 * in AArch32, 40 in AArch64 (the vendor's aarch64 nvt_dmasys reads the
 * addresses at 8 and 24, size at 32, pattern at 36).
 */
typedef struct {
	unsigned int dst_ddr_id;
	unsigned long dst_addr;		/* physical */
	unsigned int src_ddr_id;	/* memcpy only */
	unsigned long src_addr;		/* memcpy only, physical */
	int size;			/* bytes, multiple of 32 */
	unsigned int pattern;		/* memset only */
} dma_util_t;

#define DMA_UTIL_IOC_MAGIC	'h'
#define DMA_UTIL_DO_DMA_MEMCPY	_IOW(DMA_UTIL_IOC_MAGIC, 1, dma_util_t)	/* 0x40186801 / 0x40286801 */
#define DMA_UTIL_DO_DMA_MEMSET	_IOW(DMA_UTIL_IOC_MAGIC, 2, dma_util_t)	/* 0x40186802 / 0x40286802 */

#if defined(__KERNEL__)
/*
 * ddr ids are those of nvtmem_get_ddrinfo() (0 on these boards). size must
 * be a multiple of 4. Both sleep until the copy is done. 0 on success,
 * -1 for a bad ddr id or size, -6 if the engine failed.
 */
int nvtmem_dma_memcpy(int dst_ddr_id, phys_addr_t dst_paddr,
		      int src_ddr_id, phys_addr_t src_paddr, int size);
int nvtmem_dma_memset(int ddr_id, phys_addr_t paddr, int size, u32 pattern);
#endif

#endif /* _COMM_NVT_DMASYS_H_ */
