/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/nvtmem0 user-space ABI (NA51068 nvtmem.ko, open_nvtmem). Numbers and
 * layouts follow the NT9832x SDK's GPL header comm/nvtmem_if.h (Novatek,
 * 2019). The HDAL user library asks for the HDAL memory area with
 * NVTMEM_GET_DTS_HDAL_BASE and maps it through mmap() on this device.
 */
#ifndef _NA51068_NVTMEM_IF_H
#define _NA51068_NVTMEM_IF_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <sys/ioctl.h>
#include <stdint.h>
#endif

#define NVTMEM_MAX_DDR		8

/* NVTMEM_ALLOC_TYPE: the caching of the next mmap() on this file */
enum {
	NVTMEM_ALLOC_CACHEABLE = 1,
	NVTMEM_ALLOC_NONCACHABLE,	/* non-cachable, non-bufferable */
	NVTMEM_ALLOC_BUFFERABLE,	/* write-combined */
};

/* NVTMEM_MEMORY_SYNC directions */
enum {
	NVTMEM_DMA_BIDIRECTIONAL = 0,	/* clean and invalidate */
	NVTMEM_DMA_TO_DEVICE = 1,	/* clean */
	NVTMEM_DMA_FROM_DEVICE = 2,	/* invalidate */
};

struct nvtmem_vaddr_info {
	uint32_t vaddr;			/* user address, cache-line aligned */
	uint32_t length;
	uint32_t dir;			/* NVTMEM_DMA_* */
};

struct nvtmem_ddr_all {
	uint32_t nr_banks;
	struct {
		uint32_t start;
		uint32_t size;
		int32_t ddrid;
	} bank[NVTMEM_MAX_DDR];
};					/* 100 bytes */

struct nvtmem_hdal_base {
	uint32_t base[NVTMEM_MAX_DDR];	/* the tree's hdal-memory/media, DDR 0 */
	uint32_t size[NVTMEM_MAX_DDR];
};					/* 64 bytes */

#define NVTMEM_IOC_MAGIC		'M'
#define NVTMEM_GIVE_FREEPAGES		_IOW(NVTMEM_IOC_MAGIC, 2, int)		/* not supported */
#define NVTMEM_FORCE_FREEPAGES		_IOW(NVTMEM_IOC_MAGIC, 3, int)		/* not supported */
#define NVTMEM_ALLOC_TYPE		_IOW(NVTMEM_IOC_MAGIC, 4, unsigned int)	/* 0x40044d04 */
#define NVTMEM_ADDR_V2P			_IOWR(NVTMEM_IOC_MAGIC, 5, unsigned int)	/* 0xc0044d05 */
#define NVTMEM_MEMORY_SYNC		_IOWR(NVTMEM_IOC_MAGIC, 6, struct nvtmem_vaddr_info)	/* 0xc00c4d06 */
#define NVTMEM_GET_DDR_MAP_ALL		_IOWR(NVTMEM_IOC_MAGIC, 7, struct nvtmem_ddr_all)	/* 0xc0644d07 */
#define NVTMEM_GET_DTS_HDAL_BASE	_IOR(NVTMEM_IOC_MAGIC, 8, struct nvtmem_hdal_base)	/* 0x80404d08 */

#endif
