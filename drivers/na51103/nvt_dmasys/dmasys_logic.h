/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Splitting of nvtmem_dma_memcpy/memset into HWCOPY linear jobs; also
 * built on the host by tests/nvt_dmasys_test.c.
 */
#ifndef NVT_DMASYS_LOGIC_H
#define NVT_DMASYS_LOGIC_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

/* largest linear job the vendor issues (the engine counts 26 bits) */
#define DMASYS_CHUNK	0x2000000u	/* 32 MiB */

/*
 * Call job(ctx, dst, src, len) for consecutive pieces of at most
 * DMASYS_CHUNK bytes; stop at the first nonzero return and pass it on.
 * src is ignored by a memset job.
 */
static inline int dmasys_split(u32 dst, u32 src, u32 size,
			       int (*job)(void *ctx, u32 dst, u32 src, u32 len),
			       void *ctx)
{
	while (size) {
		u32 len = size > DMASYS_CHUNK ? DMASYS_CHUNK : size;
		int ret = job(ctx, dst, src, len);

		if (ret)
			return ret;
		dst += len;
		src += len;
		size -= len;
	}
	return 0;
}

/* user space requests (/dev/dma_util) must be multiples of 32 bytes */
#define DMASYS_UTIL_ALIGN	32u
/* kernel callers: multiples of 4 */
#define DMASYS_ALIGN		4u

#endif /* NVT_DMASYS_LOGIC_H */
