// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_ai: the NA51103 AI engines' driver (vendor hdal/kdrv_ai/
 * kdrv_ai.ko 01.04.2212210). It binds the board's "nvt,kdrv_ai" node
 * (NUE 0xF0420000, NUE2 0xF0430000, CNN 0xF0400000; SPI 72 / 73 / 75),
 * sets the three engines up (kdrv_ai_eng.c: clocks, SRAM, reset, link-list
 * jobs, interrupts, timeouts) for open_kflow_ai (include/kdrv_ai/
 * kdrv_ai.h), and creates /dev/nvt_ai_module0 with the version ioctl
 * libvendor_ai checks before it opens a network. The device layout
 * follows Novatek's GPL kdrv_ai ai_main.c / ai_ioctl.c (NT9856x SDK,
 * kdrv_ai 01.16).
 */
#include <linux/cdev.h>
#include <linux/compat.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <kflow_ai/kflow_ai_net_abi.h>
#include "kdrv_ai_int.h"

#define KDRV_AI_NAME		"nvt_ai_module"

static int ai_net_supported_num = KFLOW_AI_NET_MAX;
module_param(ai_net_supported_num, int, 0444);
MODULE_PARM_DESC(ai_net_supported_num, "set ai_net_supported_number");

static struct {
	dev_t devt;
	struct cdev cdev;
	struct class *cls;
	struct device *dev;
	unsigned int calls[256];
	bool unknown_seen[256];
	struct proc_dir_entry *proc;
} kai;

int kdrv_ai_drv_get_net_supported_num(void)
{
	return ai_net_supported_num;
}
EXPORT_SYMBOL(kdrv_ai_drv_get_net_supported_num);

static int kdrv_ai_open(struct inode *inode, struct file *file)
{
	return 0;
}

static int kdrv_ai_release(struct inode *inode, struct file *file)
{
	return 0;
}

static long kdrv_ai_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	unsigned int nr = _IOC_NR(cmd);

	if (_IOC_TYPE(cmd) != AI_IOC_COMMON_TYPE)
		return -ENOIOCTLCMD;
	kai.calls[nr]++;
	if (cmd == AI_IOC_GET_VER) {
		static const char ver[32] = KDRV_AI_IMPL_VERSION;

		/* the argument is the caller's buffer, as the vendor's */
		return copy_to_user((void __user *)arg, ver,
				    sizeof(KDRV_AI_IMPL_VERSION)) ? -EFAULT : 0;
	}
	/*
	 * The vendor's other commands drive the engines from user space
	 * (open / set / trigger of a link list with its own structures);
	 * libvendor_ai in the App does not use them: networks run through
	 * /dev/kflow_ai_net.
	 */
	if (!kai.unknown_seen[nr]) {
		kai.unknown_seen[nr] = true;
		pr_warn("kdrv_ai: ioctl %u (0x%08x) not supported (networks run through /dev/kflow_ai_net)\n",
			nr, cmd);
	}
	return -EIO;
}

#ifdef CONFIG_COMPAT
/*
 * 32-bit user space on an AArch64 kernel (an AArch32 libvendor_ai): the
 * same commands and layouts -- every field is a 32-bit word -- with the
 * pointer argument widened.
 */
static long kdrv_ai_ioctl_compat(struct file *file, unsigned int cmd, unsigned long arg)
{
	return kdrv_ai_ioctl(file, cmd, (unsigned long)compat_ptr(arg));
}
#endif

static const struct file_operations kdrv_ai_fops = {
	.owner		= THIS_MODULE,
	.open		= kdrv_ai_open,
	.release	= kdrv_ai_release,
	.unlocked_ioctl	= kdrv_ai_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl	= kdrv_ai_ioctl_compat,
#endif
};

static int kdrv_ai_info_show(struct seq_file *m, void *v)
{
	unsigned int i;

	seq_printf(m, "open_kdrv_ai %s (ABI of kdrv_ai %s)\n", KDRV_AI_IMPL_VERSION,
		   KDRV_AI_IMPL_VERSION);
	seq_puts(m, "engine window          irq  clock  lists     errors timeouts resets busy_ms  queued state\n");
	for (i = 0; i < ARRAY_SIZE(kai_engs); i++) {
		struct kai_eng *e = &kai_engs[i];

		if (!e->d)
			continue;
		if (!e->base) {
			seq_printf(m, "%-6s (absent)\n", e->d->name);
			continue;
		}
		seq_printf(m, "%-6s 0x%08llx+0x%-4llx %-4d %-6s %-9llu %-6llu %-8llu %-6llu %-8llu %-6u %s\n",
			   e->d->name, (unsigned long long)e->phys, (unsigned long long)e->size,
			   e->irq, e->clk ? "on" : "-", e->jobs, e->errors, e->timeouts,
			   e->resets, div_u64(e->busy_ns, 1000000), e->queued,
			   e->cur ? "running" : "idle");
	}
	seq_puts(m, "ioctl calls:");
	for (i = 0; i < ARRAY_SIZE(kai.calls); i++)
		if (kai.calls[i])
			seq_printf(m, " %u:%u", i, kai.calls[i]);
	seq_putc(m, '\n');
	return 0;
}

static int kdrv_ai_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, kdrv_ai_info_show, NULL);
}

static const struct proc_ops kdrv_ai_info_ops = {
	.proc_open	= kdrv_ai_info_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static int kdrv_ai_probe(struct platform_device *pdev)
{
	int ret, i, up = 0;

	for (i = 0; i < KDRV_AI_ENG_CNN2; i++) {
		ret = kai_eng_init(pdev, i);
		if (ret == -EPROBE_DEFER)	/* probed again once the interrupt is there */
			goto err_eng;
		if (!ret)
			up++;
	}
	ret = alloc_chrdev_region(&kai.devt, 0, 1, KDRV_AI_NAME);
	if (ret)
		goto err_eng;
	cdev_init(&kai.cdev, &kdrv_ai_fops);
	kai.cdev.owner = THIS_MODULE;
	ret = cdev_add(&kai.cdev, kai.devt, 1);
	if (ret)
		goto err_region;
	kai.cls = class_create(THIS_MODULE, KDRV_AI_NAME);
	if (IS_ERR(kai.cls)) {
		ret = PTR_ERR(kai.cls);
		goto err_cdev;
	}
	kai.dev = device_create(kai.cls, &pdev->dev, kai.devt, NULL, KDRV_AI_NAME "%d", 0);
	if (IS_ERR(kai.dev)) {
		ret = PTR_ERR(kai.dev);
		goto err_class;
	}
	kai.proc = proc_mkdir("kdrv_ai", NULL);
	if (kai.proc)
		proc_create("info", 0444, kai.proc, &kdrv_ai_info_ops);
	dev_info(&pdev->dev, "kdrv_ai %s (open): /dev/%s0; %d of 3 engines (CNN, NUE, NUE2)\n",
		 KDRV_AI_IMPL_VERSION, KDRV_AI_NAME, up);
	return 0;

err_class:
	class_destroy(kai.cls);
err_cdev:
	cdev_del(&kai.cdev);
err_region:
	unregister_chrdev_region(kai.devt, 1);
err_eng:
	for (i = 0; i < KDRV_AI_ENG_CNN2; i++)
		kai_eng_exit(i);
	return ret;
}

static int kdrv_ai_remove(struct platform_device *pdev)
{
	int i;

	if (kai.proc)
		proc_remove(kai.proc);
	device_destroy(kai.cls, kai.devt);
	class_destroy(kai.cls);
	cdev_del(&kai.cdev);
	unregister_chrdev_region(kai.devt, 1);
	for (i = 0; i < KDRV_AI_ENG_CNN2; i++)
		kai_eng_exit(i);
	return 0;
}

static const struct of_device_id kdrv_ai_of_match[] = {
	{ .compatible = "nvt,kdrv_ai" },
	{ }
};
MODULE_DEVICE_TABLE(of, kdrv_ai_of_match);

static struct platform_driver kdrv_ai_driver = {
	.probe	= kdrv_ai_probe,
	.remove	= kdrv_ai_remove,
	.driver	= {
		.name		= "kdrv_ai",
		.of_match_table	= kdrv_ai_of_match,
	},
};
module_platform_driver(kdrv_ai_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NA51103 AI engines (CNN, NUE, NUE2): link-list jobs; /dev/nvt_ai_module0");
MODULE_VERSION(KDRV_AI_IMPL_VERSION);
