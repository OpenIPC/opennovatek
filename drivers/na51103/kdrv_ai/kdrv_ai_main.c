// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_ai: the NA51103 AI engines' driver (vendor hdal/kdrv_ai/
 * kdrv_ai.ko 01.04.2212210) as far as user space sees it: the "nvt,kdrv_ai"
 * node (NUE 0xF0420000, NUE2 0xF0430000, CNN 0xF0400000), /dev/nvt_ai_module0
 * and its version ioctl, which libvendor_ai checks before it opens a
 * network. The engines themselves (link-list execution) are not
 * implemented: open_kflow_ai reports every network it is asked to run as
 * failed. The device layout follows Novatek's GPL kdrv_ai ai_main.c / ai_ioctl.c
 * (NT9856x SDK, kdrv_ai 01.16).
 */
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <kflow_ai/kflow_ai_net_abi.h>

#define KDRV_AI_NAME		"nvt_ai_module"
#define KDRV_AI_ENGINES		3

static const char *const kdrv_ai_eng_name[KDRV_AI_ENGINES] = { "NUE", "NUE2", "CNN" };

static struct {
	dev_t devt;
	struct cdev cdev;
	struct class *cls;
	struct device *dev;
	struct resource *res[KDRV_AI_ENGINES];
	int irq[KDRV_AI_ENGINES];
	unsigned int calls[256];
	bool unknown_seen[256];
	struct proc_dir_entry *proc;
} kai;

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
	 * The rest drive the engines directly (open / trigger / wait done of
	 * a link list); libvendor_ai in the App does not use them.
	 */
	if (!kai.unknown_seen[nr]) {
		kai.unknown_seen[nr] = true;
		pr_warn("kdrv_ai: ioctl %u (0x%08x): the AI engines are not implemented\n",
			nr, cmd);
	}
	return -EIO;
}

static const struct file_operations kdrv_ai_fops = {
	.owner		= THIS_MODULE,
	.open		= kdrv_ai_open,
	.release	= kdrv_ai_release,
	.unlocked_ioctl	= kdrv_ai_ioctl,
};

static int kdrv_ai_info_show(struct seq_file *m, void *v)
{
	unsigned int i;

	seq_printf(m, "open_kdrv_ai %s (ABI of kdrv_ai %s)\n", KDRV_AI_IMPL_VERSION,
		   KDRV_AI_IMPL_VERSION);
	seq_puts(m, "engines: not implemented\n");
	for (i = 0; i < KDRV_AI_ENGINES; i++)
		if (kai.res[i])
			seq_printf(m, "  %-4s 0x%08llx+0x%llx irq %d\n", kdrv_ai_eng_name[i],
				   (unsigned long long)kai.res[i]->start,
				   (unsigned long long)resource_size(kai.res[i]), kai.irq[i]);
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
	int ret, i;

	for (i = 0; i < KDRV_AI_ENGINES; i++) {
		kai.res[i] = platform_get_resource(pdev, IORESOURCE_MEM, i);
		kai.irq[i] = platform_get_irq_optional(pdev, i);
	}
	ret = alloc_chrdev_region(&kai.devt, 0, 1, KDRV_AI_NAME);
	if (ret)
		return ret;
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
	dev_info(&pdev->dev, "kdrv_ai %s (open): /dev/%s0; AI engines not implemented\n",
		 KDRV_AI_IMPL_VERSION, KDRV_AI_NAME);
	return 0;

err_class:
	class_destroy(kai.cls);
err_cdev:
	cdev_del(&kai.cdev);
err_region:
	unregister_chrdev_region(kai.devt, 1);
	return ret;
}

static int kdrv_ai_remove(struct platform_device *pdev)
{
	if (kai.proc)
		proc_remove(kai.proc);
	device_destroy(kai.cls, kai.devt);
	class_destroy(kai.cls);
	cdev_del(&kai.cdev);
	unregister_chrdev_region(kai.devt, 1);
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
MODULE_DESCRIPTION("AI engines' device and version (/dev/nvt_ai_module0), no engines");
MODULE_VERSION(KDRV_AI_IMPL_VERSION);
