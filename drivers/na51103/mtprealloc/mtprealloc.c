// SPDX-License-Identifier: GPL-2.0
/*
 * Open replacement for mtprealloc.ko: 81 physically contiguous buffers
 * allocated once, at load time, for the MT7601U USB Wi-Fi driver, which
 * gets them through RTMPQMemAddr() each time it brings its interface up
 * rather than allocating 16 and 32 KiB blocks from a fragmented heap.
 *
 * The address handed back with each buffer is its physical address; the
 * Wi-Fi driver gives it to the USB host controller as the URB's
 * transfer_dma. That only holds where DMA addresses are physical addresses,
 * as on NA51103 (no IOMMU, no DMA offset).
 */
#define pr_fmt(fmt) "mtprealloc: " fmt

#include <linux/init.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/slab.h>

#include <xm/mtprealloc.h>

#include "mtprealloc_slots.h"

static void *bufs[MTPREALLOC_NSLOTS];
static dma_addr_t bufs_dma[MTPREALLOC_NSLOTS];

void *RTMPQMemAddr(int size, int index, dma_addr_t *dma_addr, int type)
{
	int slot = mtprealloc_slot(size, index, type);

	if (slot < 0) {
		pr_warn("no buffer for type %d index %d size %d\n",
			type, index, size);
		return NULL;
	}
	pr_debug("%s: type %d index %d -> slot %d\n", __func__, type, index, slot);
	*dma_addr = bufs_dma[slot];
	return bufs[slot];
}
EXPORT_SYMBOL(RTMPQMemAddr);

static void mtprealloc_free(void)
{
	int i;

	for (i = 0; i < MTPREALLOC_NSLOTS; i++) {
		kfree(bufs[i]);
		bufs[i] = NULL;
	}
}

static int __init mtprealloc_init(void)
{
	int i;

	for (i = 0; i < MTPREALLOC_NSLOTS; i++) {
		bufs[i] = kmalloc(mtprealloc_slot_size(i), GFP_KERNEL);
		if (!bufs[i]) {
			mtprealloc_free();
			return -ENOMEM;
		}
		bufs_dma[i] = (dma_addr_t)virt_to_phys(bufs[i]);
	}
	pr_info("install prealloc ok\n");
	return 0;
}
module_init(mtprealloc_init);

static void __exit mtprealloc_exit(void)
{
	mtprealloc_free();
	pr_info("remove prealloc ok\n");
}
module_exit(mtprealloc_exit);

MODULE_DESCRIPTION("Preallocated USB buffers for the MT7601U Wi-Fi driver (mtprealloc replacement)");
MODULE_LICENSE("GPL");
