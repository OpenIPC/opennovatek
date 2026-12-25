// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvtmem: NA51068's HDAL memory library (vendor nvtmem.ko).
 *
 * On NA51103 this is part of the kernel; on NA51068 it is a module loaded
 * right after kwrap. It provides:
 *  - the calls other modules use (linux/soc/nvt/nvtmem.h): CMA buffers from
 *    area 0 (HDAL) and 1 (DSP), address translation, the DDR map and the
 *    per-device version registry;
 *  - /dev/nvtmem0, through which the HDAL user library learns the HDAL
 *    memory area (NVTMEM_GET_DTS_HDAL_BASE) and maps it (mmap at its
 *    physical address), or maps fresh CMA buffers (mmap below it);
 *  - /proc/nvtmem/{dram_map,version}.
 * The HDAL area is the tree's hdal-memory/media reg, the DDR map its
 * ddr_chip_mapping/mapping (<ddr id, chip id, start, size> per DDR).
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/platform_device.h>
#include <linux/string.h>
#include <linux/soc/nvt/nvtmem.h>
#include <comm/nvtmem_if.h>
#include <kwrap/cpu.h>
#include "nvtmem_map.h"

static struct nvtmem_map nvtmem_map;
static LIST_HEAD(ver_list);
static DEFINE_MUTEX(ver_lock);
static struct proc_dir_entry *proc_root;

/* ---- exported calls --------------------------------------------------------- */

void *nvtmem_alloc_buffer(struct nvt_fmem_mem_info_t *info)
{
	return fmem_alloc_from_cma(info, 0);
}
EXPORT_SYMBOL(nvtmem_alloc_buffer);

int nvtmem_release_buffer(void *handle)
{
	return fmem_release_from_cma(handle, 0);
}
EXPORT_SYMBOL(nvtmem_release_buffer);

void *nvtmem_alloc_dsp_buffer(struct nvt_fmem_mem_info_t *info)
{
	return fmem_alloc_from_cma(info, 1);
}
EXPORT_SYMBOL(nvtmem_alloc_dsp_buffer);

int nvtmem_release_dsp_buffer(void *handle)
{
	return fmem_release_from_cma(handle, 1);
}
EXPORT_SYMBOL(nvtmem_release_dsp_buffer);

phys_addr_t nvtmem_va_to_pa(unsigned int vaddr)
{
	return fmem_lookup_pa(vaddr);
}
EXPORT_SYMBOL(nvtmem_va_to_pa);

void nvtmem_get_ddrinfo(nvtmem_ddrinfo_t *info)
{
	nvtmem_map_ddrinfo(&nvtmem_map, info);
}
EXPORT_SYMBOL(nvtmem_get_ddrinfo);

static struct nvtmem_ver_info_t *ver_find(struct platform_device *pdev)
{
	struct nvtmem_ver_info_t *v;

	list_for_each_entry(v, &ver_list, list)
		if (v->pdev == pdev)
			return v;
	return NULL;
}

/* version is "a.b.c.d" */
int nvtmem_version_register(struct platform_device *pdev, char *version)
{
	struct nvtmem_ver_info_t *v;
	int ret = 0;

	if (!pdev || !version)
		return -EINVAL;
	mutex_lock(&ver_lock);
	if (ver_find(pdev)) {
		pr_err("nvtmem: device %s is already added\n", pdev->name);
		ret = -EEXIST;
		goto out;
	}
	v = kzalloc(sizeof(*v), GFP_KERNEL);
	if (!v) {
		ret = -ENOMEM;
		goto out;
	}
	if (sscanf(version, "%u.%u.%u.%u", &v->version, &v->patch_level,
		   &v->sub_level, &v->extra_ver) < 1) {
		pr_err("nvtmem: bad version \"%s\" from %s\n", version, pdev->name);
		kfree(v);
		ret = -EINVAL;
		goto out;
	}
	v->pdev = pdev;
	v->id = pdev->id;
	list_add_tail(&v->list, &ver_list);
out:
	mutex_unlock(&ver_lock);
	return ret;
}
EXPORT_SYMBOL(nvtmem_version_register);

int nvtmem_version_unregister(struct platform_device *pdev)
{
	struct nvtmem_ver_info_t *v;

	mutex_lock(&ver_lock);
	v = ver_find(pdev);
	if (v) {
		list_del(&v->list);
		kfree(v);
	}
	mutex_unlock(&ver_lock);
	if (!v) {
		pr_err("nvtmem: device %s was not added\n", pdev ? pdev->name : "(null)");
		return -EINVAL;
	}
	return 0;
}
EXPORT_SYMBOL(nvtmem_version_unregister);

/* ---- /dev/nvtmem0 ------------------------------------------------------------- */

struct nvtmem_alloc {
	struct nvt_fmem_mem_info_t info;	/* filled by fmem */
	void *handle;
	struct list_head list;
};

struct nvtmem_file {
	struct mutex lock;
	u32 alloc_type;				/* NVTMEM_ALLOC_*, 0 until set */
	struct list_head allocs;
};

static int nvtmem_open(struct inode *inode, struct file *f)
{
	struct nvtmem_file *nf = kzalloc(sizeof(*nf), GFP_KERNEL);

	if (!nf)
		return -ENOMEM;
	mutex_init(&nf->lock);
	INIT_LIST_HEAD(&nf->allocs);
	f->private_data = nf;
	return 0;
}

static int nvtmem_release(struct inode *inode, struct file *f)
{
	struct nvtmem_file *nf = f->private_data;
	struct nvtmem_alloc *a, *n;

	list_for_each_entry_safe(a, n, &nf->allocs, list) {
		if (fmem_release_from_cma(a->handle, 0))
			pr_err("nvtmem: fmem release from cma failed\n");
		list_del(&a->list);
		kfree(a);
	}
	kfree(nf);
	return 0;
}

static int nvtmem_mmap(struct file *f, struct vm_area_struct *vma)
{
	struct nvtmem_file *nf = f->private_data;
	unsigned long len = vma->vm_end - vma->vm_start;
	u32 off = (u32)(vma->vm_pgoff << PAGE_SHIFT);
	struct nvtmem_alloc *a = NULL;
	u32 type;
	int where, ret;

	mutex_lock(&nf->lock);
	type = nf->alloc_type;
	if (type < NVTMEM_ALLOC_CACHEABLE || type > NVTMEM_ALLOC_BUFFERABLE) {
		pr_err("nvtmem: mmap without NVTMEM_ALLOC_TYPE (%u)\n", type);
		ret = -EINVAL;
		goto out;
	}
	where = nvtmem_map_in_hdal(&nvtmem_map, off, len);
	if (where < 0) {
		pr_err("nvtmem: 0x%x + 0x%lx is beyond the HDAL area\n", off, len);
		ret = -EINVAL;
		goto out;
	}
	if (where == 0) {
		/* below the HDAL area: a new CMA buffer, at offset off into it */
		a = kzalloc(sizeof(*a), GFP_KERNEL);
		if (!a) {
			ret = -ENOMEM;
			goto out;
		}
		nvt_fmem_mem_info_init(&a->info, type, len + off, NULL);
		a->handle = fmem_alloc_from_cma(&a->info, 0);
		if (!a->handle) {
			pr_err("nvtmem: no 0x%lx bytes from CMA\n", len);
			kfree(a);
			ret = -ENOMEM;
			goto out;
		}
		off += a->info.paddr;
	}
	if (type == NVTMEM_ALLOC_NONCACHABLE)
		vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
	else if (type == NVTMEM_ALLOC_BUFFERABLE)
		vma->vm_page_prot = pgprot_writecombine(vma->vm_page_prot);
	ret = remap_pfn_range(vma, vma->vm_start, off >> PAGE_SHIFT, len, vma->vm_page_prot);
	if (ret) {
		if (a) {
			fmem_release_from_cma(a->handle, 0);
			kfree(a);
		}
		goto out;
	}
	if (a)
		list_add_tail(&a->list, &nf->allocs);
out:
	mutex_unlock(&nf->lock);
	return ret;
}

static long nvtmem_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct nvtmem_file *nf = f->private_data;
	void __user *up = (void __user *)arg;

	switch (cmd) {
	case NVTMEM_ALLOC_TYPE: {
		u32 t;

		if (get_user(t, (u32 __user *)up))
			return -EFAULT;
		mutex_lock(&nf->lock);
		nf->alloc_type = t;
		mutex_unlock(&nf->lock);
		return 0;
	}
	case NVTMEM_ADDR_V2P: {
		u32 va;
		phys_addr_t pa;

		if (get_user(va, (u32 __user *)up))
			return -EFAULT;
		pa = fmem_lookup_pa(va);
		if (pa == (phys_addr_t)-1)
			return -EFAULT;
		return put_user((u32)pa, (u32 __user *)up);
	}
	case NVTMEM_MEMORY_SYNC: {
		struct nvtmem_vaddr_info vi;

		if (copy_from_user(&vi, up, sizeof(vi)))
			return -EFAULT;
		vos_cpu_dcache_sync(vi.vaddr, vi.length, vi.dir);
		return 0;
	}
	case NVTMEM_GET_DDR_MAP_ALL: {
		struct nvtmem_ddr_all all;

		nvtmem_map_ddr_all(&nvtmem_map, &all);
		return copy_to_user(up, &all, sizeof(all)) ? -EFAULT : 0;
	}
	case NVTMEM_GET_DTS_HDAL_BASE: {
		struct nvtmem_hdal_base hb;

		BUILD_BUG_ON(sizeof(hb) != 64);
		memcpy(hb.base, nvtmem_map.hdal_base, sizeof(hb.base));
		memcpy(hb.size, nvtmem_map.hdal_size, sizeof(hb.size));
		return copy_to_user(up, &hb, sizeof(hb)) ? -EFAULT : 0;
	}
	}
	pr_err("nvtmem: unknown cmd 0x%x\n", cmd);
	return -ENOTTY;
}

static const struct file_operations nvtmem_fops = {
	.owner = THIS_MODULE,
	.open = nvtmem_open,
	.release = nvtmem_release,
	.mmap = nvtmem_mmap,
	.unlocked_ioctl = nvtmem_ioctl,
	.llseek = no_llseek,
};

static struct miscdevice nvtmem_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "nvtmem0",
	.fops = &nvtmem_fops,
};

/* ---- /proc/nvtmem --------------------------------------------------------- */

static int dram_map_show(struct seq_file *m, void *v)
{
	int i;

	seq_puts(m, "DRAM mapping relationship:\n");
	for (i = 0; i < MAX_DDR_NR; i++) {
		const struct nvtmem_map_entry *e = &nvtmem_map.e[i];

		if (e->active)
			seq_printf(m, "\tCHIP id: %d DRAM ID: %d Addr: 0x%08x size: 0x%08x\n",
				   e->chipid, e->ddrid, e->start, e->size);
	}
	seq_printf(m, "\tHDAL base addr: 0x%08x size: 0x%08x\n",
		   nvtmem_map.hdal_base[0], nvtmem_map.hdal_size[0]);
	return 0;
}

static int version_show(struct seq_file *m, void *v)
{
	struct nvtmem_ver_info_t *vi;

	seq_printf(m, "Version: %s\n", NVT_HDAL_MEM_VERSION);
	mutex_lock(&ver_lock);
	list_for_each_entry(vi, &ver_list, list)
		seq_printf(m, "Device %s id %d: %u.%u.%u.%u\n", vi->pdev->name, vi->id,
			   vi->version, vi->patch_level, vi->sub_level, vi->extra_ver);
	mutex_unlock(&ver_lock);
	return 0;
}

static int dram_map_open(struct inode *inode, struct file *f)
{
	return single_open(f, dram_map_show, NULL);
}

static int version_open(struct inode *inode, struct file *f)
{
	return single_open(f, version_show, NULL);
}

static const struct proc_ops dram_map_ops = {
	.proc_open = dram_map_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops version_ops = {
	.proc_open = version_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ---- the tree --------------------------------------------------------------- */

static void nvtmem_load_dt(void)
{
	struct device_node *np, *media;
	u32 *cells = NULL, reg[2];
	int n = 0;

	np = of_find_node_by_name(NULL, "ddr_chip_mapping");
	if (np) {
		n = of_property_count_u32_elems(np, "mapping");
		if (n > 0) {
			cells = kcalloc(n, sizeof(u32), GFP_KERNEL);
			if (!cells || of_property_read_u32_array(np, "mapping", cells, n))
				n = 0;
		}
		of_node_put(np);
	}
	if (!n)
		pr_info("nvtmem: no ddr_chip_mapping in the tree, one DDR\n");
	nvtmem_map_parse(&nvtmem_map, n ? cells : NULL, n);
	kfree(cells);

	np = of_find_node_by_name(NULL, "hdal-memory");
	if (!np) {
		pr_warn("nvtmem: no hdal-memory node in the tree\n");
		return;
	}
	media = of_get_child_by_name(np, "media");
	if (media && !of_property_read_u32_array(media, "reg", reg, 2)) {
		nvtmem_map.hdal_base[0] = reg[0];
		nvtmem_map.hdal_size[0] = reg[1];
	} else {
		pr_warn("nvtmem: no hdal-memory/media reg in the tree\n");
	}
	of_node_put(media);
	of_node_put(np);
}

static int __init nvtmem_init(void)
{
	int ret;

	nvtmem_load_dt();
	proc_root = proc_mkdir("nvtmem", NULL);
	if (!proc_root ||
	    !proc_create("version", 0444, proc_root, &version_ops) ||
	    !proc_create("dram_map", 0444, proc_root, &dram_map_ops)) {
		proc_remove(proc_root);
		return -ENOMEM;
	}
	ret = misc_register(&nvtmem_misc);
	if (ret) {
		pr_err("nvtmem: register misc device failed\n");
		proc_remove(proc_root);
		return ret;
	}
	pr_info("nvtmem: open nvtmem %s, HDAL area 0x%08x + 0x%08x\n", NVT_HDAL_MEM_VERSION,
		nvtmem_map.hdal_base[0], nvtmem_map.hdal_size[0]);
	return 0;
}

static void __exit nvtmem_exit(void)
{
	struct nvtmem_ver_info_t *v, *n;

	misc_deregister(&nvtmem_misc);
	proc_remove(proc_root);
	list_for_each_entry_safe(v, n, &ver_list, list) {
		list_del(&v->list);
		kfree(v);
	}
}

module_init(nvtmem_init);
module_exit(nvtmem_exit);

MODULE_DESCRIPTION("NVT Memory Library (open nvtmem)");
MODULE_LICENSE("GPL");
MODULE_VERSION(NVT_HDAL_MEM_VERSION);
