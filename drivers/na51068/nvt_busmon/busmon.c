// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_busmon: NA51068 bus monitor debug driver (vendor nvt_busmon.ko).
 *
 * Binds "nvt,nvt_busmon" (busmon@fe000000: the clock generator's window,
 * whose 0x10/0x40/0x44 registers hold the bus monitor controls and the
 * last-access records) and creates /dev/nvt_busmon0 (no ioctls) and
 * /proc/busmon/{cmd,help}:
 *
 *   echo w apbstart > /proc/busmon/cmd   start APB/AHB access recording (0x10 bit 9)
 *   echo w axidebug > /proc/busmon/cmd   start AXI debug counting      (0x10 bit 8)
 *   echo r apbparse > /proc/busmon/cmd   print the last APB0/1 and AHB0/1 addresses
 *   echo r axiparse > /proc/busmon/cmd   dump the AXI controllers' counters
 *
 * The vendor names the recorded addresses and AXI ports from its own
 * tables; this one prints the raw values (see README.md). No board loads it.
 * The window is shared with the clock driver, so it is mapped, not claimed.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>

#define DRV_NAME		"nvt_busmon"
#define BUSMON_CTRL		0x10
#define BUSMON_CTRL_AXIDEBUG	(1u << 8)
#define BUSMON_CTRL_APBSTART	(1u << 9)
#define BUSMON_APB_REC		0x40	/* [15:0] APB0, [31:16] APB1 address */
#define BUSMON_AHB_REC		0x44	/* [15:0] AHB0, [31:16] AHB1 address */
#define BUSMON_AXIC_BASE	0xFE700400
#define BUSMON_AXIC_SIZE	0x200

static int busmon_debug_level = 1;
module_param(busmon_debug_level, int, 0644);
MODULE_PARM_DESC(busmon_debug_level, "Debug message level");

static struct {
	void __iomem *base;
	dev_t devt;
	struct cdev cdev;
	struct class *class;
	struct device *cdevice;
	struct proc_dir_entry *proc_root;
} bm;

static void busmon_set(u32 bits)
{
	writel(readl(bm.base + BUSMON_CTRL) | bits, bm.base + BUSMON_CTRL);
}

static void busmon_apbparse(void)
{
	u32 apb = readl(bm.base + BUSMON_APB_REC), ahb = readl(bm.base + BUSMON_AHB_REC);

	pr_info("busmon: APB0-ADDR-0x%04X\n", apb & 0xFFFF);
	pr_info("busmon: APB1-ADDR-0x%04X\n", apb >> 16);
	pr_info("busmon: AHB0-ADDR-0x%04X\n", ahb & 0xFFFF);
	pr_info("busmon: AHB1-ADDR-0x%04X\n", ahb >> 16);
}

static void busmon_axiparse(void)
{
	void __iomem *p = ioremap(BUSMON_AXIC_BASE, BUSMON_AXIC_SIZE);
	unsigned int i;

	if (!p) {
		pr_err("busmon: cannot map the AXI controllers\n");
		return;
	}
	pr_info("busmon: AXIC (0x%08X):\n", BUSMON_AXIC_BASE);
	for (i = 0; i < BUSMON_AXIC_SIZE; i += 16)
		pr_info("busmon: +0x%03x: %08x %08x %08x %08x\n", i, readl(p + i),
			readl(p + i + 4), readl(p + i + 8), readl(p + i + 12));
	iounmap(p);
}

static long busmon_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	return -ENOTTY;
}

static int busmon_open(struct inode *inode, struct file *f)
{
	return 0;
}

static const struct file_operations busmon_fops = {
	.owner = THIS_MODULE,
	.open = busmon_open,
	.unlocked_ioctl = busmon_ioctl,
	.llseek = no_llseek,
};

static int busmon_help_show(struct seq_file *m, void *v)
{
	seq_puts(m, "========================================\n"
		 "echo w apbstart > /proc/busmon/cmd\n"
		 "echo r apbparse > /proc/busmon/cmd\n"
		 "echo w axidebug > /proc/busmon/cmd\n"
		 "echo r axiparse > /proc/busmon/cmd\n");
	return 0;
}

static int busmon_cmd_show(struct seq_file *m, void *v)
{
	seq_printf(m, "ctrl 0x%08x apb 0x%08x ahb 0x%08x\n", readl(bm.base + BUSMON_CTRL),
		   readl(bm.base + BUSMON_APB_REC), readl(bm.base + BUSMON_AHB_REC));
	return 0;
}

static int busmon_help_open(struct inode *inode, struct file *f)
{
	return single_open(f, busmon_help_show, NULL);
}

static int busmon_cmd_open(struct inode *inode, struct file *f)
{
	return single_open(f, busmon_cmd_show, NULL);
}

static ssize_t busmon_cmd_write(struct file *f, const char __user *ubuf, size_t len, loff_t *ppos)
{
	char buf[32], op[4], what[16];

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	if (sscanf(buf, "%3s %15s", op, what) != 2)
		return -EINVAL;
	if (!strcmp(op, "w") && !strcmp(what, "apbstart")) {
		busmon_set(BUSMON_CTRL_APBSTART);
		pr_info("busmon: BUSMON APB-RECORD START\n");
	} else if (!strcmp(op, "w") && !strcmp(what, "axidebug")) {
		busmon_set(BUSMON_CTRL_AXIDEBUG);
		pr_info("busmon: BUSMON AXI-DEBUG START\n");
	} else if (!strcmp(op, "r") && !strcmp(what, "apbparse")) {
		busmon_apbparse();
	} else if (!strcmp(op, "r") && !strcmp(what, "axiparse")) {
		busmon_axiparse();
	} else {
		pr_warn("busmon: Invalid CMD \"%s %s\"\n", op, what);
		return -EINVAL;
	}
	return len;
}

static const struct proc_ops busmon_help_ops = {
	.proc_open = busmon_help_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops busmon_cmd_ops = {
	.proc_open = busmon_cmd_open,
	.proc_read = seq_read,
	.proc_write = busmon_cmd_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static void busmon_teardown(void)
{
	proc_remove(bm.proc_root);
	bm.proc_root = NULL;
	if (bm.cdevice)
		device_destroy(bm.class, bm.devt);
	bm.cdevice = NULL;
	if (!IS_ERR_OR_NULL(bm.class))
		class_destroy(bm.class);
	bm.class = NULL;
	if (bm.devt) {
		cdev_del(&bm.cdev);
		unregister_chrdev_region(bm.devt, 1);
	}
	bm.devt = 0;
}

static int busmon_probe(struct platform_device *pdev)
{
	struct resource *res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	int ret;

	if (!res)
		return -ENODEV;
	bm.base = devm_ioremap(&pdev->dev, res->start, resource_size(res));
	if (!bm.base)
		return -ENOMEM;
	ret = alloc_chrdev_region(&bm.devt, 0, 1, DRV_NAME);
	if (ret)
		return ret;
	cdev_init(&bm.cdev, &busmon_fops);
	bm.cdev.owner = THIS_MODULE;
	ret = cdev_add(&bm.cdev, bm.devt, 1);
	if (ret) {
		unregister_chrdev_region(bm.devt, 1);
		bm.devt = 0;
		return ret;
	}
	bm.class = class_create(THIS_MODULE, DRV_NAME);
	if (IS_ERR(bm.class)) {
		ret = PTR_ERR(bm.class);
		goto err;
	}
	bm.cdevice = device_create(bm.class, &pdev->dev, bm.devt, NULL, DRV_NAME "%d", 0);
	if (IS_ERR(bm.cdevice)) {
		ret = PTR_ERR(bm.cdevice);
		bm.cdevice = NULL;
		goto err;
	}
	bm.proc_root = proc_mkdir("busmon", NULL);
	if (!bm.proc_root || !proc_create("cmd", 0664, bm.proc_root, &busmon_cmd_ops) ||
	    !proc_create("help", 0444, bm.proc_root, &busmon_help_ops)) {
		ret = -ENOMEM;
		goto err;
	}
	return 0;
err:
	busmon_teardown();
	return ret;
}

static int busmon_remove(struct platform_device *pdev)
{
	busmon_teardown();
	return 0;
}

static const struct of_device_id busmon_of_match[] = {
	{ .compatible = "nvt,nvt_busmon" },
	{ }
};
MODULE_DEVICE_TABLE(of, busmon_of_match);

static struct platform_driver busmon_driver = {
	.probe = busmon_probe,
	.remove = busmon_remove,
	.driver = {
		.name = DRV_NAME,
		.of_match_table = busmon_of_match,
	},
};
module_platform_driver(busmon_driver);

MODULE_DESCRIPTION("busmon driver (open)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.00.000");
