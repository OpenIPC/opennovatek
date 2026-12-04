// SPDX-License-Identifier: GPL-2.0
/*
 * /proc/xm/xminfo for the Xiongmai NA51103 boards' stock root file system.
 *
 * Xiongmai's 4.19 kernel builds this file into init/main.c: early on it
 * parses the /chosen xm_bootargs property its U-Boot writes (console and
 * App autostart flags, MACs, IDs, which system / romfs copy booted, the
 * backup state), and creates /proc/xm/xminfo. The stock /etc/init.d/rcS
 * reads xmboot_sys and romfs_index there to find the usr, custom, logo and
 * mtd partitions (mtdblock<romfs+1> and on), and XmServices_Mgr reads it
 * too; without the file rcS mounts usr from mtdblock1 and the App never
 * starts. OpenIPC's 5.10 kernel has no such thing, so this module provides
 * it; load it before rcS mounts the partitions.
 *
 * Writing "xmkenv=N" or "sdcd=N" (64 bytes at most) sets those two values;
 * with xmkenv at 1 the file lists sdcd as well. xminfo(name) reads them, as
 * the vendor kernel's export of that name does.
 */
#define pr_fmt(fmt) "xm_info: " fmt

#include <linux/module.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>

#include "xm_info_text.h"

static struct xm_info xi;
static DEFINE_SPINLOCK(xi_lock);
static struct proc_dir_entry *xm_dir;

int xminfo(const char *name)
{
	unsigned long flags;
	int v;

	spin_lock_irqsave(&xi_lock, flags);
	v = xm_info_key(&xi, name);
	spin_unlock_irqrestore(&xi_lock, flags);
	return v;
}
EXPORT_SYMBOL(xminfo);

static int xm_info_show(struct seq_file *m, void *v)
{
	char *buf = kmalloc(PAGE_SIZE, GFP_KERNEL);
	unsigned long flags;

	if (!buf)
		return -ENOMEM;
	spin_lock_irqsave(&xi_lock, flags);
	xm_info_format(&xi, buf, PAGE_SIZE);
	spin_unlock_irqrestore(&xi_lock, flags);
	seq_puts(m, buf);
	kfree(buf);
	return 0;
}

static int xm_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, xm_info_show, NULL);
}

static ssize_t xm_info_proc_write(struct file *file, const char __user *ubuf,
				  size_t len, loff_t *ppos)
{
	char buf[XM_INFO_WRITE_MAX];
	unsigned long flags;

	if (len > XM_INFO_WRITE_MAX) {
		pr_err("@xminfo_proc_write(), len=%zu >%d <Error>\n", len, XM_INFO_WRITE_MAX);
		return -EINVAL;
	}
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	spin_lock_irqsave(&xi_lock, flags);
	xm_info_write(&xi, buf, len);
	spin_unlock_irqrestore(&xi_lock, flags);
	return len;
}

static const struct proc_ops xm_info_fops = {
	.proc_open = xm_info_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = xm_info_proc_write,
};

static int __init xm_info_init_module(void)
{
	char args[XM_INFO_ARGS_MAX];
	struct device_node *chosen;
	const char *p = NULL;

	xm_info_init(&xi);
	args[0] = 0;
	chosen = of_find_node_by_path("/chosen");
	if (chosen && !of_property_read_string(chosen, "xm_bootargs", &p) && p)
		strscpy(args, p, sizeof(args));
	of_node_put(chosen);
	if (!args[0])
		pr_warn("no /chosen xm_bootargs: all zero\n");
	xm_info_parse(&xi, args);
	pr_info("xm_bootargs is: %s\n", args);

	xm_dir = proc_mkdir("xm", NULL);
	if (!xm_dir || !proc_create("xminfo", 0644, xm_dir, &xm_info_fops)) {
		pr_err("create xminfo failed\n");
		proc_remove(xm_dir);
		return -ENOMEM;
	}
	return 0;
}

static void __exit xm_info_exit_module(void)
{
	proc_remove(xm_dir);
}

module_init(xm_info_init_module);
module_exit(xm_info_exit_module);
MODULE_DESCRIPTION("Xiongmai /proc/xm/xminfo from the /chosen xm_bootargs (open)");
MODULE_LICENSE("GPL");
