// SPDX-License-Identifier: GPL-2.0
/*
 * open_drvdump: the vendor drvdump.ko binds "nvt,nvt_drvdump" (drvdump@0,
 * no registers) and creates /proc/nvt_info/drvdump/info; reading it prints
 * a "####### DRVDUMP ######" banner to the kernel log and returns nothing.
 * It is a hook for driver state dumps that the NT9832x SDK leaves empty;
 * no board script loads it. This one does the same, and also removes its
 * /proc entries on unload (the vendor's do not go away).
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

static struct proc_dir_entry *drvdump_dir;

static int drvdump_info_show(struct seq_file *m, void *v)
{
	pr_info("####### DRVDUMP ######\n");
	return 0;
}

static int drvdump_info_open(struct inode *inode, struct file *f)
{
	return single_open(f, drvdump_info_show, NULL);
}

static const struct proc_ops drvdump_info_ops = {
	.proc_open = drvdump_info_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int drvdump_probe(struct platform_device *pdev)
{
	/* /proc/nvt_info is the kernel's (CONFIG_NVT_INFO) */
	drvdump_dir = proc_mkdir("nvt_info/drvdump", NULL);
	if (!drvdump_dir) {
		dev_err(&pdev->dev, "failed to create Module root\n");
		return -EINVAL;
	}
	if (!proc_create("info", 0444, drvdump_dir, &drvdump_info_ops)) {
		dev_err(&pdev->dev, "failed to create proc drvdump!\n");
		proc_remove(drvdump_dir);
		drvdump_dir = NULL;
		return -EINVAL;
	}
	return 0;
}

static int drvdump_remove(struct platform_device *pdev)
{
	proc_remove(drvdump_dir);
	drvdump_dir = NULL;
	return 0;
}

static const struct of_device_id drvdump_of_match[] = {
	{ .compatible = "nvt,nvt_drvdump" },
	{ }
};
MODULE_DEVICE_TABLE(of, drvdump_of_match);

static struct platform_driver drvdump_driver = {
	.probe = drvdump_probe,
	.remove = drvdump_remove,
	.driver = {
		.name = "nvt_drvdump",
		.of_match_table = drvdump_of_match,
	},
};
module_platform_driver(drvdump_driver);

MODULE_DESCRIPTION("drvdump driver (open)");
MODULE_LICENSE("GPL");
