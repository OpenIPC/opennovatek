// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_dmasys for NA51068: memcpy and memset on physical memory with
 * the FTDMAC030 controller (through the kernel's dmaengine driver), as
 * nvtmem_dma_memcpy() and nvtmem_dma_memset() for other modules and as
 * /dev/dma_util for user space.
 *
 * Same interface as NA51103's open_nvt_dmasys (include/comm/nvt_dmasys.h,
 * the splitting in ../../na51103/nvt_dmasys/dmasys_logic.h). What differs:
 * the engine (NA51103 has the HWCOPY block, NA51068 the FTDMAC030), and the
 * DDR map, which on NA51068 comes from the device tree's ddr_chip_mapping
 * node (<ddr_id chip_id start size> per DDR) because the vendor scripts load
 * this module before nvtmem.
 */
#include <linux/completion.h>
#include <linux/dmaengine.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/uaccess.h>
#include <plat/ftdmac030.h>
#include <comm/nvt_dmasys.h>
#include "../../na51103/nvt_dmasys/dmasys_logic.h"
#include "dmasys_map.h"

#define DMASYS_EFAIL	(-6)	/* the vendor's "engine failed" result */
#define DMASYS_TIMEOUT	msecs_to_jiffies(5000)

static struct dmasys_map ddr_map;
static struct dma_chan *dma_chan;
/* one caller at a time, like the vendor (keeps the pieces of a call together) */
static DEFINE_MUTEX(dma_lock);

static void dmasys_done(void *arg)
{
	complete(arg);
}

static int dmasys_job(void *ctx, u32 dst, u32 src, u32 len)
{
	/* the FTDMAC030 driver takes only descriptors acked up front */
	const unsigned long flags = DMA_PREP_INTERRUPT | DMA_CTRL_ACK;
	const u32 *pattern = ctx;
	struct dma_async_tx_descriptor *tx;
	DECLARE_COMPLETION_ONSTACK(done);
	enum dma_status st;
	dma_cookie_t cookie;

	if (pattern)
		tx = dmaengine_prep_dma_memset(dma_chan, dst, *pattern, len, flags);
	else
		/* 4.9 has no dmaengine_prep_dma_memcpy() wrapper yet */
		tx = dma_chan->device->device_prep_dma_memcpy(dma_chan, dst, src, len, flags);
	if (!tx) {
		pr_err("nvt_dmasys: Set DMA failed!!\n");
		return DMASYS_EFAIL;
	}
	tx->callback = dmasys_done;
	tx->callback_param = &done;
	cookie = dmaengine_submit(tx);
	if (dma_submit_error(cookie)) {
		pr_err("nvt_dmasys: DMA submit failed\n");
		return DMASYS_EFAIL;
	}
	dma_async_issue_pending(dma_chan);
	if (!wait_for_completion_timeout(&done, DMASYS_TIMEOUT)) {
		pr_err("nvt_dmasys: Timeout in DMA channel: %d\n", dma_chan->chan_id);
		dmaengine_terminate_all(dma_chan);
		return DMASYS_EFAIL;
	}
	st = dma_async_is_tx_complete(dma_chan, cookie, NULL, NULL);
	if (st != DMA_COMPLETE) {
		pr_err("nvt_dmasys: %s 0x%x len 0x%x failed (%d)\n",
		       pattern ? "memset" : "memcpy", dst, len, st);
		return DMASYS_EFAIL;
	}
	return 0;
}

int nvtmem_dma_memcpy(int dst_ddr_id, phys_addr_t dst_paddr,
		      int src_ddr_id, phys_addr_t src_paddr, int size)
{
	int ret;

	if (!dmasys_map_find(&ddr_map, src_ddr_id)) {
		pr_err("Not find src ddr id %d\n", src_ddr_id);
		return -1;
	}
	if (!dmasys_map_find(&ddr_map, dst_ddr_id)) {
		pr_err("Not find dst ddr id %d\n", dst_ddr_id);
		return -1;
	}
	if (size < 0 || (size & (DMASYS_ALIGN - 1))) {
		pr_err("size must 4 bytes alignment\n");
		return -1;
	}
	mutex_lock(&dma_lock);
	ret = dmasys_split(dst_paddr, src_paddr, size, dmasys_job, NULL);
	mutex_unlock(&dma_lock);
	return ret;
}
EXPORT_SYMBOL(nvtmem_dma_memcpy);

int nvtmem_dma_memset(int ddr_id, phys_addr_t paddr, int size, u32 pattern)
{
	int ret;

	if (!dmasys_map_find(&ddr_map, ddr_id)) {
		pr_err("Not find ddr id %d\n", ddr_id);
		return -1;
	}
	if (size < 0 || (size & (DMASYS_ALIGN - 1))) {
		pr_err("size must 4 bytes alignment\n");
		return -1;
	}
	mutex_lock(&dma_lock);
	ret = dmasys_split(paddr, 0, size, dmasys_job, &pattern);
	mutex_unlock(&dma_lock);
	return ret;
}
EXPORT_SYMBOL(nvtmem_dma_memset);

static long dma_util_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	dma_util_t p;
	int ret;

	if (cmd != DMA_UTIL_DO_DMA_MEMCPY && cmd != DMA_UTIL_DO_DMA_MEMSET)
		return -ENOTTY;
	if (copy_from_user(&p, (void __user *)arg, sizeof(p)))
		return -EFAULT;
	if (p.size <= 0 || (p.size & (DMASYS_UTIL_ALIGN - 1))) {
		pr_err("dma_util_ioctl: size: %d is not %d alignment!\n",
		       p.size, DMASYS_UTIL_ALIGN);
		return -EINVAL;
	}
	if (!dmasys_map_range_ok(&ddr_map, p.dst_ddr_id, p.dst_addr, p.size)) {
		pr_err("dma_util_ioctl: dst ddr%u 0x%lx size %d out of range\n",
		       p.dst_ddr_id, p.dst_addr, p.size);
		return -EINVAL;
	}
	if (cmd == DMA_UTIL_DO_DMA_MEMCPY) {
		if (!dmasys_map_range_ok(&ddr_map, p.src_ddr_id, p.src_addr, p.size)) {
			pr_err("dma_util_ioctl: src ddr%u 0x%lx size %d out of range\n",
			       p.src_ddr_id, p.src_addr, p.size);
			return -EINVAL;
		}
		ret = nvtmem_dma_memcpy(p.dst_ddr_id, p.dst_addr,
					p.src_ddr_id, p.src_addr, p.size);
	} else {
		ret = nvtmem_dma_memset(p.dst_ddr_id, p.dst_addr, p.size, p.pattern);
	}
	return ret ? -EIO : 0;
}

static const struct file_operations dma_util_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = dma_util_ioctl,
	.compat_ioctl = dma_util_ioctl,
};

static struct miscdevice dma_util_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "dma_util",
	.fops = &dma_util_fops,
	.mode = 0600,
};

/* ddr_chip_mapping { mapping = <ddr chip start size>, ...; } or one DDR at 0 */
static void dmasys_read_map(void)
{
	u32 cells[DMASYS_MAP_MAX * 4];
	struct device_node *np;
	int n = 0;

	np = of_find_node_by_name(NULL, "ddr_chip_mapping");
	if (np) {
		n = of_property_count_u32_elems(np, "mapping");
		if (n > (int)ARRAY_SIZE(cells))
			n = ARRAY_SIZE(cells);
		if (n > 0 && of_property_read_u32_array(np, "mapping", cells, n))
			n = 0;
		of_node_put(np);
	}
	if (n <= 0)
		pr_info("nvt_dmasys: ddr_chip_mapping doesn't exist in dts! Create default table\n");
	dmasys_map_parse(&ddr_map, cells, n > 0 ? n : 0);
}

/* any FTDMAC030 channel the tree leaves free, memory to memory */
static struct ftdmac030_dma_slave dma_slave = {
	.id = -1,
	.channels = FTDMAC030_CHANNEL_ALL,
	.handshake = -1,
};

static int __init dma_util_init(void)
{
	dma_cap_mask_t mask;
	int ret;

	dmasys_read_map();
	dma_cap_zero(mask);
	dma_cap_set(DMA_MEMCPY, mask);
	/* the filter keeps a pointer to dma_slave in the channel */
	dma_chan = dma_request_channel(mask, ftdmac030_chan_filter, &dma_slave);
	if (!dma_chan) {
		pr_err("nvt_dmasys: dmac030 request channel fail\n");
		return -ENODEV;
	}
	ret = misc_register(&dma_util_dev);
	if (ret) {
		pr_err("dma_util_init, misc_register fail!\n");
		dma_release_channel(dma_chan);
		return ret;
	}
	pr_info("dma_util_init, VER: 1.0.4 (open), FTDMAC030 channel %d, %d DDR(s)\n",
		dma_chan->chan_id, ddr_map.n);
	return 0;
}
module_init(dma_util_init);

static void __exit dma_util_exit(void)
{
	misc_deregister(&dma_util_dev);
	dma_release_channel(dma_chan);
}
module_exit(dma_util_exit);

MODULE_DESCRIPTION("DMA memcpy/memset on the FTDMAC030 (open nvt_dmasys, NA51068)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0.4");
