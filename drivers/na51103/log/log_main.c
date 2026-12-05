// SPDX-License-Identifier: GPL-2.0
/*
 * open_log: module parameters, /dev/log_vg and module setup.
 *
 * /dev/log_vg (misc) takes the user library's printm lines and version
 * numbers (IOCTL_* in <comm/log.h>) and maps LOG_SHM_SIZE bytes in which
 * the library keeps its own message rings, read back through /proc.
 */
#include <linux/fs.h>
#include <linux/gfp.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/uaccess.h>
#include <comm/log.h>
#include <nvt_compat.h>
#include "log_int.h"

char *crash_notify = "/mnt/mtd/crash.sh";
module_param(crash_notify, charp, 0644);
MODULE_PARM_DESC(crash_notify, "Set crash notify script for user");

/* uint as in the vendor build; -1 (4294967295) disables printm */
unsigned int log_mode;
module_param_named(mode, log_mode, uint, 0644);
MODULE_PARM_DESC(mode, "mode");

unsigned int log_feature;
module_param_named(feature, log_feature, uint, 0644);
MODULE_PARM_DESC(feature, "feature");

unsigned int log_ksize = 1024;
module_param(log_ksize, uint, 0444);
MODULE_PARM_DESC(log_ksize, "log_ksize");

static long log_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *up = (void __user *)arg;
	char msg[256];
	long n;

	switch (cmd) {
	case IOCTL_PRINTM:
	case IOCTL_PRINTM_WITH_PANIC:
		/* the vendor copies MAX_STRING_LEN bytes; take up to 255 */
		n = strncpy_from_user(msg, up, sizeof(msg) - 1);
		if (n < 0)
			return -EFAULT;
		msg[n] = '\0';
		printm("UR", "(%d)%s", task_pid_nr(current), msg);
		if (cmd == IOCTL_PRINTM_WITH_PANIC)
			damnit("UR");
		return 0;
	case IOCTL_SET_HDAL_VERSION:
		return get_user(lg.hdal_version, (u32 __user *)up) ? -EFAULT : 0;
	case IOCTL_SET_IMPL_VERSION:
		return get_user(lg.impl_version, (u32 __user *)up) ? -EFAULT : 0;
	case IOCTL_GET_HDAL_DBGMODE:
		return put_user(lg.hdal_flow_flag, (u32 __user *)up) ? -EFAULT : 0;
	}
	return -ENOTTY;
}

static int log_mmap(struct file *file, struct vm_area_struct *vma)
{
	unsigned long size = vma->vm_end - vma->vm_start;
	unsigned long off = vma->vm_pgoff << PAGE_SHIFT;

	if (!lg.shm || off >= LOG_SHM_SIZE || size > LOG_SHM_SIZE - off)
		return -EINVAL;
	/* cacheable, like the kernel's own view of the area */
	if (remap_pfn_range(vma, vma->vm_start,
			    (virt_to_phys(lg.shm) + off) >> PAGE_SHIFT, size,
			    vma->vm_page_prot)) {
		pr_err("Error to remap mmap\n");
		return -EAGAIN;
	}
	return 0;
}

static const struct file_operations log_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = log_ioctl,
	/* the arguments (text, u32) are alike in both widths */
	NVT_COMPAT_PTR_IOCTL
	.mmap = log_mmap,
};

static struct miscdevice log_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "log_vg",
	.fops = &log_fops,
};

static int __init log_init(void)
{
	int ret;

	lg.shm = alloc_pages_exact(LOG_SHM_SIZE, GFP_KERNEL | __GFP_ZERO);
	if (!lg.shm) {
		pr_err("Error to allocate mmap buffer\n");
		return -ENOMEM;
	}
	ret = log_core_init();
	if (ret)
		goto err_shm;
	ret = log_proc_init();
	if (ret)
		goto err_core;
	ret = misc_register(&log_dev);
	if (ret)
		goto err_proc;
	pr_info("log.ko v2.15 (open): mmap %#lx size 0x%x, log %uK, mode %d\n",
		(unsigned long)lg.shm, LOG_SHM_SIZE, log_ksize, LOG_MODE());
	return 0;

err_proc:
	log_proc_exit();
	vg_info_exit();
err_core:
	log_core_exit();
err_shm:
	free_pages_exact(lg.shm, LOG_SHM_SIZE);
	lg.shm = NULL;
	return ret;
}
module_init(log_init);

static void __exit log_exit(void)
{
	misc_deregister(&log_dev);
	log_proc_exit();
	vg_info_exit();
	log_core_exit();
	free_pages_exact(lg.shm, LOG_SHM_SIZE);
}
module_exit(log_exit);

MODULE_DESCRIPTION("videograph log, printm and util helpers (open log)");
MODULE_LICENSE("GPL");
MODULE_VERSION("v2.15");
