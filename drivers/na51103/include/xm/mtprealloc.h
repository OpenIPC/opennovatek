/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_mtprealloc.ko: USB buffers set aside at boot for the MediaTek
 * MT7601U Wi-Fi driver (mt7601Usta.ko), which takes them instead of
 * allocating its own when it is built with its buffer-preallocation option.
 */
#ifndef XM_MTPREALLOC_H
#define XM_MTPREALLOC_H

#include <linux/types.h>

/* Buffer types (the last argument) and what mt7601Usta asks for. */
#define MTPREALLOC_TX_FIRST	0	/* 0..4, index 0..13: 0x3804 bytes */
#define MTPREALLOC_TX_LAST	4
#define MTPREALLOC_TX_PER_TYPE	14
#define MTPREALLOC_MGMT_0	0x46	/* index ignored: 0xf04 bytes */
#define MTPREALLOC_MGMT_1	0x47
#define MTPREALLOC_RX_FIRST	0x48	/* 0x48..0x4f, index ignored: 0x6000 */
#define MTPREALLOC_RX_LAST	0x4f
#define MTPREALLOC_CMD		0x50	/* index ignored: 0x400 bytes */

/*
 * Return the preallocated buffer for (@type, @index) and store its physical
 * address (what the USB host controller is given as transfer_dma) in
 * *@dma_addr, or return NULL without touching *@dma_addr if there is no
 * such buffer or it is smaller than @size. The same call always returns the
 * same buffer; the caller never frees it.
 */
void *RTMPQMemAddr(int size, int index, dma_addr_t *dma_addr, int type);

#endif
