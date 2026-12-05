// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_dmasys: memcpy and memset on physical memory with the HWCOPY
 * engine (open_kdrv_hwcopy, engine 0), as nvtmem_dma_memcpy() and
 * nvtmem_dma_memset() for other modules and as /dev/dma_util for user
 * space. Each call is split into linear jobs of at most 32 MiB that run
 * one after the other; the call returns when the last one is done.
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <nvt_abi.h>
#include <nvt_compat.h>
#include <linux/soc/nvt/nvtmem.h>
#include <comm/hwcopy.h>
#include <comm/nvt_dmasys.h>
#include "dmasys_logic.h"

#define DMASYS_ENGINE	0
#define DMASYS_EFAIL	(-6)	/* the vendor's "engine failed" result */

static nvtmem_ddrinfo_t ddrinfo;
/* one caller at a time, like the vendor (keeps the jobs of a call together) */
static DEFINE_MUTEX(dma_lock);

static const struct membank_s *dmasys_bank(int ddr_id)
{
	int i;

	for (i = 0; i < ddrinfo.nr_banks && i < MAX_DDR_NR; i++)
		if ((int)ddrinfo.bank[i].ddrid == ddr_id)
			return &ddrinfo.bank[i];
	return NULL;
}

NVT_ABI_SIZE(dma_util_t, 0x18, 0x28);
NVT_ABI_OFFSET(dma_util_t, src_addr, 0x0c, 0x18);
NVT_ABI_OFFSET(dma_util_t, size, 0x10, 0x20);
NVT_ABI_VALUE(DMA_UTIL_DO_DMA_MEMCPY, 0x40186801, 0x40286801);

/* the HWCOPY engine takes 32-bit physical addresses */
static bool dmasys_below_4g(u64 pa, u32 size)
{
	return pa + size <= 0x100000000ull;
}

/*
 * the range lies in that DDR (when nvtmem knows its extent) and below 4 GiB,
 * which is what the engine addresses
 */
static bool dmasys_range_ok(int ddr_id, unsigned long pa, u32 size)
{
	const struct membank_s *b = dmasys_bank(ddr_id);

	if (!b || !dmasys_below_4g(pa, size))
		return false;
	if (!b->size)
		return true;
	return pa >= b->start && (u64)pa + size <= (u64)b->start + b->size;
}

static int dmasys_job(void *ctx, u32 dst, u32 src, u32 len)
{
	const u32 *pattern = ctx;
	struct hwcopy_mem mdst = { .type = HWCOPY_MEM_DST, .addr = dst };
	struct hwcopy_mem msrc = { .type = HWCOPY_MEM_SRC, .addr = src, .next = &mdst };
	struct hwcopy_data data = { .pattern = pattern ? *pattern : 0, .length = len };
	struct hwcopy_request req = {
		.cmd = pattern ? HWCOPY_LINEAR_SET : HWCOPY_LINEAR_COPY,
		.mem = pattern ? &mdst : &msrc,
		.data = &data,
	};
	const char *what = pattern ? "linear_set" : "linear_copy";
	int ret;

	ret = kdrv_hwcopy_open(DMASYS_ENGINE);
	if (ret) {
		pr_err("call %s: fail to open hwcopy, chip_id = %d, ret = %d\n",
		       what, DMASYS_ENGINE, ret);
		return DMASYS_EFAIL;
	}
	ret = kdrv_hwcopy_trigger(DMASYS_ENGINE, &req, NULL);
	kdrv_hwcopy_close(DMASYS_ENGINE);
	if (ret) {
		pr_err("call %s: fail to trigger hwcopy, chip_id = %d, ret = %d\n",
		       what, DMASYS_ENGINE, ret);
		return DMASYS_EFAIL;
	}
	return 0;
}

int nvtmem_dma_memcpy(int dst_ddr_id, phys_addr_t dst_paddr,
		      int src_ddr_id, phys_addr_t src_paddr, int size)
{
	int ret;

	if (!dmasys_bank(src_ddr_id)) {
		pr_err("Not find src ddr id %d\n", src_ddr_id);
		return -1;
	}
	if (!dmasys_bank(dst_ddr_id)) {
		pr_err("Not find dst ddr id %d\n", dst_ddr_id);
		return -1;
	}
	if (size < 0 || (size & (DMASYS_ALIGN - 1))) {
		pr_err("size must 4 bytes alignment\n");
		return -1;
	}
	if (!dmasys_below_4g(dst_paddr, size) || !dmasys_below_4g(src_paddr, size)) {
		pr_err("address beyond the engine's 32 bits\n");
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

	if (!dmasys_bank(ddr_id)) {
		pr_err("Not find ddr id %d\n", ddr_id);
		return -1;
	}
	if (size < 0 || (size & (DMASYS_ALIGN - 1))) {
		pr_err("size must 4 bytes alignment\n");
		return -1;
	}
	if (!dmasys_below_4g(paddr, size)) {
		pr_err("address beyond the engine's 32 bits\n");
		return -1;
	}
	mutex_lock(&dma_lock);
	ret = dmasys_split(paddr, 0, size, dmasys_job, &pattern);
	mutex_unlock(&dma_lock);
	return ret;
}
EXPORT_SYMBOL(nvtmem_dma_memset);

static long dma_util_do(unsigned int cmd, dma_util_t p);

static long dma_util_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	dma_util_t p;

	if (cmd != DMA_UTIL_DO_DMA_MEMCPY && cmd != DMA_UTIL_DO_DMA_MEMSET)
		return -ENOTTY;
	if (copy_from_user(&p, (void __user *)(uintptr_t)arg, sizeof(p)))
		return -EFAULT;
	return dma_util_do(cmd, p);
}

#if NVT_HAVE_COMPAT
/* a 32-bit caller: the AArch32 dma_util_t (24 bytes, 0x40186801/2) */
struct dma_util32 {
	u32 dst_ddr_id, dst_addr, src_ddr_id, src_addr;
	int size;
	u32 pattern;
};
NVT_COMPAT_SIZE(struct dma_util32, 0x18);

static long dma_util_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct dma_util32 s;
	dma_util_t p;

	if (cmd == _IOW(DMA_UTIL_IOC_MAGIC, 1, struct dma_util32))
		cmd = DMA_UTIL_DO_DMA_MEMCPY;
	else if (cmd == _IOW(DMA_UTIL_IOC_MAGIC, 2, struct dma_util32))
		cmd = DMA_UTIL_DO_DMA_MEMSET;
	else
		return -ENOTTY;
	if (copy_from_user(&s, compat_ptr(arg), sizeof(s)))
		return -EFAULT;
	p.dst_ddr_id = s.dst_ddr_id;
	p.dst_addr = s.dst_addr;
	p.src_ddr_id = s.src_ddr_id;
	p.src_addr = s.src_addr;
	p.size = s.size;
	p.pattern = s.pattern;
	return dma_util_do(cmd, p);
}
#endif

static long dma_util_do(unsigned int cmd, dma_util_t p)
{
	int ret;

	if (p.size <= 0 || (p.size & (DMASYS_UTIL_ALIGN - 1))) {
		pr_err("dma_util_ioctl: size: %d is not %d alignment!\n",
		       p.size, DMASYS_UTIL_ALIGN);
		return -EINVAL;
	}
	if (!dmasys_range_ok(p.dst_ddr_id, p.dst_addr, p.size)) {
		pr_err("dma_util_ioctl: dst ddr%u 0x%lx size %d out of range\n",
		       p.dst_ddr_id, p.dst_addr, p.size);
		return -EINVAL;
	}
	if (cmd == DMA_UTIL_DO_DMA_MEMCPY) {
		if (!dmasys_range_ok(p.src_ddr_id, p.src_addr, p.size)) {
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
	NVT_COMPAT_IOCTL(dma_util_compat_ioctl)
};

static struct miscdevice dma_util_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "dma_util",
	.fops = &dma_util_fops,
	.mode = 0600,
};

static int __init dma_util_init(void)
{
	int ret;

	nvtmem_get_ddrinfo(&ddrinfo);
	ret = misc_register(&dma_util_dev);
	if (ret) {
		pr_err("dma_util_init, misc_register fail!\n");
		return ret;
	}
	pr_info("dma_util_init, VER: 1.1.4 (open), %d DDR bank(s)\n", ddrinfo.nr_banks);
	return 0;
}
module_init(dma_util_init);

static void __exit dma_util_exit(void)
{
	misc_deregister(&dma_util_dev);
}
module_exit(dma_util_exit);

MODULE_DESCRIPTION("DMA memcpy/memset on the HWCOPY engine (open nvt_dmasys)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.1.4");
