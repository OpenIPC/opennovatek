// SPDX-License-Identifier: GPL-2.0
/*
 * open_ddr_arb: DDR arbiter priority control for NA51103 (nvt_arb@f0080000,
 * "nvt,nvt_arb"), the part of the vendor ddr_arb.ko that the load scripts
 * use: /proc/nvt_drv_sys/dram_info.
 *
 *	echo w pri <ch> <pri> [rw] > /proc/nvt_drv_sys/dram_info
 *	echo w dy_pri <axi ch> <pri> <rw> > /proc/nvt_drv_sys/dram_info
 *	echo w grant <dram> <ch> <cnt> > /proc/nvt_drv_sys/dram_info
 *	cat /proc/nvt_drv_sys/dram_info
 *
 * pri: 0 urgent, 1 high, 2 middle, 3 low; rw: 0 read, 1 write.
 */
#include <linux/kernel.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include "arb_logic.h"

static struct {
	void __iomem *base;
	spinlock_t lock;
	struct proc_dir_entry *dir;
} arb = {
	.lock = __SPIN_LOCK_UNLOCKED(arb.lock),
};

static void arb_rmw(struct arb_field f, unsigned int v)
{
	writel(arb_field_set(readl(arb.base + f.reg), f, v), arb.base + f.reg);
}

static void arb_apply(const struct arb_cmd *c)
{
	unsigned long fl;

	spin_lock_irqsave(&arb.lock, fl);
	switch (c->kind) {
	case ARB_CMD_PRI:
		if (c->rw != 0)
			arb_rmw(arb_pri_field(c->ch, 1), c->val);
		if (c->rw != 1)
			arb_rmw(arb_pri_field(c->ch, 0), c->val);
		break;
	case ARB_CMD_DY_PRI:
		/* enable bits are only ever set, as the vendor driver does */
		writel(readl(arb.base + ARB_DYN_EN) | BIT(arb_dyn_en_bit(c->ch, c->rw)),
		       arb.base + ARB_DYN_EN);
		arb_rmw(arb_dyn_pri_field(c->ch, c->rw), c->val);
		break;
	case ARB_CMD_GRANT: {
		struct arb_field f = arb_grant_field(c->ch);

		arb_rmw(f, c->val);
		f.reg = ARB_GRANT_B;
		arb_rmw(f, c->val);
		break;
	}
	}
	spin_unlock_irqrestore(&arb.lock, fl);
}

static ssize_t dram_info_write(struct file *file, const char __user *ubuf, size_t len, loff_t *ppos)
{
	struct arb_cmd c;
	char buf[64];

	if (!len || len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';
	if (arb_parse(buf, &c)) {
		pr_warn("dram_info: w pri <ch 0-63> <pri 0-3> [rw 0/1] | w dy_pri <ch 0-7> <pri 0-3> <rw 0/1> | w grant <dram 0> <ch 0-7> <cnt 0-15>\n");
		return -EINVAL;
	}
	if (c.dram != 0)
		return -ENODEV;	/* one DRAM arbiter on NA51103 */
	arb_apply(&c);
	return len;
}

/* percent, 0 if the monitor window is not set up */
static unsigned int pct(u32 num, u32 den)
{
	return den ? (unsigned int)div_u64((u64)num * 100, den) : 0;
}

static int dram_info_show(struct seq_file *sf, void *v)
{
	static const char dyn_name[] = "UHMLN";
	u32 period, util, eff, en, dyn, w, r;
	unsigned int ch;

	period = readl(arb.base + ARB_MON_PERIOD) & ~0xfu;
	util = readl(arb.base + (((readl(arb.base + ARB_CHIP_VER) >> 24) & 0x48) == 0x08 ?
				 ARB_MON_UTIL_B : ARB_MON_UTIL_A));
	eff = readl(arb.base + ARB_MON_EFF);

	seq_puts(sf, "======================dram1 info==================\n");
	seq_printf(sf, "BUSY: %u\n", pct(util, period));
	seq_printf(sf, "EFF: %u\n", pct(eff, util));
	seq_printf(sf, "UTI: %u\n", pct(eff, period));
	if (!period)
		seq_puts(sf, "(bandwidth monitor not running)\n");
	seq_puts(sf, "==================================================\n");

	seq_puts(sf, "                ");
	for (ch = 0; ch < ARB_DYN_CHANNELS; ch++)
		seq_printf(sf, "  %u  ", ch);
	seq_puts(sf, "\ngrant           ");
	w = readl(arb.base + ARB_GRANT_A);
	for (ch = 0; ch < ARB_DYN_CHANNELS; ch++)
		seq_printf(sf, "  %u  ", arb_field_get(w, arb_grant_field(ch)));

	en = readl(arb.base + ARB_DYN_EN);
	dyn = readl(arb.base + ARB_DYN_PRI);
	seq_puts(sf, "\nr dynamic pri   ");
	for (ch = 0; ch < ARB_DYN_CHANNELS; ch++)
		seq_printf(sf, "  %c  ", en & BIT(arb_dyn_en_bit(ch, 0)) ?
			   dyn_name[arb_field_get(dyn, arb_dyn_pri_field(ch, 0))] : 'N');
	seq_puts(sf, "\nw dynamic pri   ");
	for (ch = 0; ch < ARB_DYN_CHANNELS; ch++)
		seq_printf(sf, "  %c  ", en & BIT(arb_dyn_en_bit(ch, 1)) ?
			   dyn_name[arb_field_get(dyn, arb_dyn_pri_field(ch, 1))] : 'N');
	seq_puts(sf, "\n==================================================\n");

	seq_puts(sf, "static pri (ch 0..63, 0 urgent .. 3 low)\nr: ");
	for (ch = 0; ch < ARB_PRI_CHANNELS; ch++) {
		struct arb_field f = arb_pri_field(ch, 0);

		r = readl(arb.base + f.reg);
		seq_printf(sf, "%u%s", arb_field_get(r, f), (ch & 15) == 15 ? " " : "");
	}
	seq_puts(sf, "\nw: ");
	for (ch = 0; ch < ARB_PRI_CHANNELS; ch++) {
		struct arb_field f = arb_pri_field(ch, 1);

		w = readl(arb.base + f.reg);
		seq_printf(sf, "%u%s", arb_field_get(w, f), (ch & 15) == 15 ? " " : "");
	}
	seq_puts(sf, "\n");
	return 0;
}

static int dram_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, dram_info_show, NULL);
}

static const struct proc_ops dram_info_fops = {
	.proc_open = dram_info_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = dram_info_write,
};

static int nvt_arb_probe(struct platform_device *pdev)
{
	void __iomem *base;

	if (arb.base)
		return -EBUSY;
	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);
	arb.base = base;

	arb.dir = proc_mkdir("nvt_drv_sys", NULL);
	if (!arb.dir || !proc_create("dram_info", 0644, arb.dir, &dram_info_fops)) {
		proc_remove(arb.dir);
		arb.dir = NULL;
		arb.base = NULL;
		return -ENOMEM;
	}
	return 0;
}

static int nvt_arb_remove(struct platform_device *pdev)
{
	proc_remove(arb.dir);
	arb.dir = NULL;
	arb.base = NULL;
	return 0;
}

static const struct of_device_id nvt_arb_of_match[] = {
	{ .compatible = "nvt,nvt_arb" },
	{ }
};
MODULE_DEVICE_TABLE(of, nvt_arb_of_match);

static struct platform_driver nvt_arb_driver = {
	.probe = nvt_arb_probe,
	.remove = nvt_arb_remove,
	.driver = {
		.name = "nvt_arb",
		.of_match_table = nvt_arb_of_match,
	},
};
module_platform_driver(nvt_arb_driver);

MODULE_DESCRIPTION("NA51103 DDR arbiter priorities (open replacement for part of ddr_arb.ko)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
