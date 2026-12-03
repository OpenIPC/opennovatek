// SPDX-License-Identifier: GPL-2.0
/*
 * open_ddr_arb for NA51068: the DDR arbiter ("MAU", nvt_arb@fc400000).
 *
 * /proc/nvt_drv_sys/dram_info: master priorities, dynamic priorities and
 * grant counts (what the boards' vg_boot.sh writes), bandwidth monitors and
 * the read-out; /proc/nvt_drv_sys/dram_protect: address-range write/read
 * protection; /dev/nvt_ddr_arb0: the monitor ioctls. The 14 symbols of the
 * vendor module are exported. Registers: docs/ddr-arb.md.
 *
 * NA51103 has the same arbiter family with another priority layout and
 * other commands, so this is NA51068's own driver (see README.md).
 */
#include <linux/cdev.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include "arb_logic.h"

#define DRV_NAME	"nvt_ddr_arb"

struct arb_mon {
	int ch;			/* DMA channel counted, -1: free */
	u32 last;		/* words in the last window */
	u64 total;		/* words since the monitor was started */
};

static void __iomem *arb_base;
static void __iomem *cg_base;
static DEFINE_SPINLOCK(arb_lock);
static DEFINE_MUTEX(arb_mutex);		/* commands, monitors */
static struct arb_mon mons[ARB_MONITORS];
static int arb_irq = -1;
static struct proc_dir_entry *proc_root;
static dev_t arb_devt;
static struct cdev arb_cdev;
static struct class *arb_class;

static u32 rd(u32 ofs)
{
	return readl(arb_base + ofs);
}

static void wr(u32 ofs, u32 v)
{
	writel(v, arb_base + ofs);
}

static void rmw(u32 ofs, u32 (*f)(u32 v, unsigned int a, unsigned int b),
		unsigned int a, unsigned int b)
{
	unsigned long fl;

	spin_lock_irqsave(&arb_lock, fl);
	wr(ofs, f(rd(ofs), a, b));
	spin_unlock_irqrestore(&arb_lock, fl);
}

/* ---- priorities, grants, channels ------------------------------------------ */

static u32 level_set(u32 v, unsigned int m, unsigned int pri)
{
	return arb_level_set(v, m, pri);
}

/* priority of master 0..7: 0 high, 1 mid, 2 low */
void dma_set_priority(int ch, int pri)
{
	if (ch < 0 || ch >= ARB_MASTERS || !arb_base)
		return;
	rmw(MAU_LEVEL, level_set, ch, pri);
}
EXPORT_SYMBOL(dma_set_priority);

static unsigned int dma_get_priority(int ch)
{
	return arb_field_get(rd(MAU_LEVEL), 2 * ch, 2);
}

static void dma_set_grant_cnt(int ch, int cnt)
{
	unsigned long fl;

	spin_lock_irqsave(&arb_lock, fl);
	wr(MAU_W_GRANT_CNT, arb_grant_set(rd(MAU_W_GRANT_CNT), ch, cnt));
	wr(MAU_R_GRANT_CNT, arb_grant_set(rd(MAU_R_GRANT_CNT), ch, cnt));
	spin_unlock_irqrestore(&arb_lock, fl);
}

static unsigned int dma_get_grant_cnt(int ch)
{
	return arb_field_get(rd(MAU_W_GRANT_CNT), 4 * ch, 4);
}

/* 0 off, 1 mid, 2 high; masters 1, 3 and 7 only */
static void dma_set_dynamic_priority(int ch, int pri)
{
	unsigned long fl;
	u32 cg;

	if (!arb_dyn_supported(ch)) {
		pr_err("ddr_arb: ch %d not support dynmaic pri\n", ch);
		return;
	}
	spin_lock_irqsave(&arb_lock, fl);
	if (cg_base) {
		cg = readl(cg_base + CG_DYN_PRI_EN);
		if (pri)
			cg |= BIT(arb_dyn_cg_bit(ch));
		else
			cg &= ~BIT(arb_dyn_cg_bit(ch));
		writel(cg, cg_base + CG_DYN_PRI_EN);
	}
	wr(MAU_DYNAMIC_PRI, arb_dyn_set(rd(MAU_DYNAMIC_PRI), ch, pri));
	spin_unlock_irqrestore(&arb_lock, fl);
}

static unsigned int dma_get_dynamic_priority(int ch)
{
	return arb_dyn_supported(ch) ? arb_field_get(rd(MAU_DYNAMIC_PRI), 2 * ch, 2) : 0;
}

void dma_channel_disable(int ch)
{
	unsigned long fl;

	if (!arb_base)
		return;
	spin_lock_irqsave(&arb_lock, fl);
	wr(MAU_CHANNEL_DISABLE, rd(MAU_CHANNEL_DISABLE) | arb_chan_disable_bits(ch));
	spin_unlock_irqrestore(&arb_lock, fl);
}
EXPORT_SYMBOL(dma_channel_disable);

void dma_channel_enable(int ch)
{
	unsigned long fl;

	if (!arb_base)
		return;
	spin_lock_irqsave(&arb_lock, fl);
	wr(MAU_CHANNEL_DISABLE, rd(MAU_CHANNEL_DISABLE) & ~arb_chan_disable_bits(ch));
	spin_unlock_irqrestore(&arb_lock, fl);
}
EXPORT_SYMBOL(dma_channel_enable);

/* a no-op in the vendor module as well */
void arb_set_priority(int is_direct)
{
}
EXPORT_SYMBOL(arb_set_priority);

/* ---- bandwidth ------------------------------------------------------------- */

static u32 dma_get_monitor_period(int id)
{
	return id ? 0 : rd(MAU_MON_PERIOD) & ~0xfu;
}

/* busy cycles of the last window (0 when the window is not set up) */
u32 dma_get_utilization(int id)
{
	if (id || !arb_base)
		return 0;
	if (!dma_get_monitor_period(0)) {
		pr_err("ddr_arb: DMA monitor period is 0\n");
		return 0;
	}
	return rd(arb_busy_reg(rd(MAU_SETTING)));
}
EXPORT_SYMBOL(dma_get_utilization);

/* data cycles of the last window (0 when nothing was busy) */
u32 dma_get_efficiency(int id)
{
	if (id || !arb_base)
		return 0;
	if (!rd(arb_busy_reg(rd(MAU_SETTING)))) {
		pr_debug("ddr_arb: DMA%d active cycle is 0\n", id);	/* idle */
		return 0;
	}
	return rd(MAU_DATA_COUNT);
}
EXPORT_SYMBOL(dma_get_efficiency);

static void dma_set_monitor_period(void)
{
	struct clk *c = clk_get(NULL, "pll3");
	unsigned long rate = 0;

	if (IS_ERR(c)) {
		pr_warn("ddr_arb: get source pll3 fail\n");
	} else {
		rate = clk_get_rate(c);
		clk_put(c);
	}
	wr(MAU_MON_PERIOD, arb_mon_period(rate, rd(MAU_SETTING)));
}

/* ---- monitors --------------------------------------------------------------- */

/* the SDK's DMA_MONITOR_CONFIG, passed by value */
struct dma_monitor_config {
	int ch;		/* DMA channel 0..79 */
	int rw;		/* 0 write, 1 read, 2 both */
};

void dma_enable_monitor(int mon, struct dma_monitor_config cfg)
{
	if (mon < 0 || mon >= ARB_MONITORS || !arb_base)
		return;
	wr(MAU_MON_SETTING(mon), arb_monitor_cfg(cfg.ch, cfg.rw));
}
EXPORT_SYMBOL(dma_enable_monitor);

void dma_disable_monitor(int mon)
{
	if (mon < 0 || mon >= ARB_MONITORS || !arb_base)
		return;
	wr(MAU_MON_SETTING(mon), 0);
}
EXPORT_SYMBOL(dma_disable_monitor);

/* words counted by monitor mon in the last window */
u32 dma_get_monitor_count(int mon)
{
	if (mon < 0 || mon >= ARB_MONITORS)
		return 0;
	/* without the update interrupt, the counter register itself */
	if (arb_irq < 0 && arb_base)
		return rd(MAU_MON_COUNTER(mon));
	return READ_ONCE(mons[mon].last);
}
EXPORT_SYMBOL(dma_get_monitor_count);

/* claim a free monitor for DMA channel ch; -1 if all are in use */
static int mon_claim(int ch, int rw)
{
	unsigned long fl;
	int n;

	for (n = 0; n < ARB_MONITORS; n++)
		if (mons[n].ch < 0)
			break;
	if (n == ARB_MONITORS)
		return -1;
	dma_enable_monitor(n, (struct dma_monitor_config){ .ch = ch, .rw = rw });
	spin_lock_irqsave(&arb_lock, fl);
	mons[n].ch = ch;
	mons[n].last = 0;
	mons[n].total = 0;
	spin_unlock_irqrestore(&arb_lock, fl);
	return n;
}

/* release monitor n; returns the bytes it counted */
static u64 mon_release(int n)
{
	unsigned long fl;
	u64 total;

	dma_disable_monitor(n);
	spin_lock_irqsave(&arb_lock, fl);
	total = mons[n].total;
	mons[n].ch = -1;
	spin_unlock_irqrestore(&arb_lock, fl);
	return total * 4;
}

/*
 * Count the DDR traffic of a processor (id 0 CPU, 1 CNN, 3 NUE, 4 NUE2,
 * 6 DSP, which takes two monitors) until mau_ch_mon_stop(). rw: 0 write,
 * 1 read, 2 both; dram must be 0. Returns 0, or 1 on error.
 */
int mau_ch_mon_start(int ch, int rw, int dram)
{
	unsigned int dma[2];
	int n, i, need;

	need = arb_mau_channels(ch, dma);
	if (!need || dram || !arb_base) {
		pr_err("ddr_arb: ch %d not support!\n", ch);
		return 1;
	}
	mutex_lock(&arb_mutex);
	for (n = 0, i = 0; n < ARB_MONITORS; n++)
		if (mons[n].ch < 0)
			i++;
	if (i < need) {
		mutex_unlock(&arb_mutex);
		pr_err("ddr_arb: monitor %s\n", need > 1 ? "not enough!, DSP need two monitor" :
		       "are all in use!");
		return 1;
	}
	for (i = 0; i < need; i++)
		mon_claim(dma[i], rw);
	mutex_unlock(&arb_mutex);
	msleep(25);
	return 0;
}
EXPORT_SYMBOL(mau_ch_mon_start);

/* stop what mau_ch_mon_start(ch) started; the bytes counted (0 if none) */
u64 mau_ch_mon_stop(int ch, int dram)
{
	unsigned int dma[2];
	int n, i, need;
	u64 bytes = 0;
	bool found = false;

	msleep(25);
	need = arb_mau_channels(ch, dma);
	if (!need || dram) {
		pr_err("ddr_arb: ch %d not support!\n", ch);
		return 0;
	}
	mutex_lock(&arb_mutex);
	for (i = 0; i < need; i++)
		for (n = 0; n < ARB_MONITORS; n++)
			if (mons[n].ch == (int)dma[i]) {
				bytes += mon_release(n);
				found = true;
				break;
			}
	mutex_unlock(&arb_mutex);
	if (!found)
		pr_err("ddr_arb: ch %d is not in monitor\n", ch);
	return bytes;
}
EXPORT_SYMBOL(mau_ch_mon_stop);

/* ---- write protection ------------------------------------------------------ */

/*
 * Protect (level 0/2) or watch (1/3) writes (0/1) or reads (2/3) of the DMA
 * channels in attr->mask to [start, start + size) (sets 0..4) or outside it
 * (set 5). id is the arbiter, 0.
 */
void arb_enable_wp(int id, int set, struct arb_wp_attr *attr)
{
	unsigned long fl;
	u32 inten, start, end, en0_ofs, en1_ofs;

	if (id || !arb_base) {
		pr_err("ddr_arb: invalid arb ch %d\n", id);
		return;
	}
	if (set < 0 || set >= ARB_WP_SETS) {
		pr_err("ddr_arb: invalid protect ch %d\n", set);
		return;
	}
	if (attr->start & 0xff) {
		pr_err("ddr_arb: starting addr not 64 eord aligned 0x%08x\n", attr->start);
		return;
	}
	if (attr->size & 0xff) {
		pr_err("ddr_arb: size not 64 eord aligned 0x%x\n", attr->size);
		return;
	}
	start = attr->start;
	if (arb_wp_end(start, attr->size, &end)) {
		pr_err("ddr_arb: empty or wrapping range 0x%08x+0x%x\n", start, attr->size);
		return;
	}
	en0_ofs = MAU_PROT_EN0(set);
	en1_ofs = MAU_PROT_EN1(set);

	spin_lock_irqsave(&arb_lock, fl);
	inten = rd(MAU_INT_ENABLE) & 0xffff0000;
	wr(MAU_INT_ENABLE, inten);
	wr(MAU_INT_STATUS, 0xffff);
	if (set == ARB_WP_OUT) {
		wr(MAU_OUT_PROT_START, start);
		wr(MAU_OUT_PROT_END, end);
	} else {
		wr(MAU_PROT_START(set), start);
		wr(MAU_PROT_END(set), end);
	}
	wr(MAU_PROT_MODE, arb_field_set(rd(MAU_PROT_MODE), arb_wp_mode_shift(set), 2, attr->level));
	wr(en0_ofs, arb_wp_en0(attr));
	wr(en1_ofs, arb_wp_en1(attr));
	wr(MAU_PROT_LV3_EN(set), arb_field_set(rd(MAU_PROT_LV3_EN(set)), arb_wp_lv3_shift(set),
					       16, arb_wp_lv3_mask(attr)));
	wr(MAU_INT_ENABLE, inten | 0xffff);
	spin_unlock_irqrestore(&arb_lock, fl);
}
EXPORT_SYMBOL(arb_enable_wp);

/* as the vendor's: also turns off the protection interrupts of every set */
void arb_disable_wp(int id, int set)
{
	unsigned long fl;

	if (id || !arb_base) {
		pr_err("ddr_arb: invalid arb ch %d\n", id);
		return;
	}
	if (set < 0 || set >= ARB_WP_SETS) {
		pr_err("ddr_arb: invalid protect ch %d\n", set);
		return;
	}
	spin_lock_irqsave(&arb_lock, fl);
	wr(MAU_PROT_EN0(set), 0);
	wr(MAU_PROT_EN1(set), 0);
	wr(MAU_PROT_LV3_EN(set), arb_field_set(rd(MAU_PROT_LV3_EN(set)), arb_wp_lv3_shift(set), 16, 0));
	wr(MAU_INT_ENABLE, rd(MAU_INT_ENABLE) & 0xffff0000);
	wr(MAU_INT_STATUS, 0xffff);
	spin_unlock_irqrestore(&arb_lock, fl);
}
EXPORT_SYMBOL(arb_disable_wp);

/* ---- interrupt ----------------------------------------------------------- */

static irqreturn_t arb_isr(int irq, void *dev)
{
	u32 sts = rd(MAU_INT_STATUS);
	int n;

	wr(MAU_INT_STATUS, sts);
	if (!(sts & 0xfffff))
		return IRQ_NONE;
	if (sts & BIT(17)) {
		spin_lock(&arb_lock);
		for (n = 0; n < ARB_MONITORS; n++) {
			u32 c = rd(MAU_MON_COUNTER(n));

			mons[n].last = c;
			mons[n].total += c;
		}
		spin_unlock(&arb_lock);
	}
	if (sts & 0xffff)
		pr_err_ratelimited("ddr_arb: protect hit, status 0x%08x, in-range info 0x%08x 0x%08x\n",
				   sts, rd(0xcc), rd(0xd0));
	if (sts & BIT(16))
		pr_err_ratelimited("ddr_arb: read timeout\n");
	return IRQ_HANDLED;
}

/* monitor window, clear and enable the read-timeout and monitor interrupts */
int arb_open(void)
{
	unsigned long fl;

	if (!arb_base)
		return -1;
	dma_set_monitor_period();
	spin_lock_irqsave(&arb_lock, fl);
	wr(MAU_INT_STATUS, rd(MAU_INT_STATUS));
	if (arb_irq >= 0)
		wr(MAU_INT_ENABLE, BIT(16) | BIT(17));
	spin_unlock_irqrestore(&arb_lock, fl);
	return 0;
}
EXPORT_SYMBOL(arb_open);

/* ---- /proc/nvt_drv_sys/dram_info -------------------------------------------- */

static int dram_info_show(struct seq_file *m, void *v)
{
	u32 period = dma_get_monitor_period(0);
	u32 util = dma_get_utilization(0), eff = dma_get_efficiency(0);
	int ch;

	/* the vendor's arithmetic: percentages of the window register value */
	seq_puts(m, "=================dram info====================\n");
	seq_printf(m, "utilization: %u\n", period ? util * 100 / period : 0);
	seq_printf(m, "efficiency: %u\n", util ? eff * 100 / util : 0);
	seq_printf(m, "bandwidth: %u\n", period ? eff * 100 / period : 0);
	seq_puts(m, "==============================================\n");
	seq_puts(m, "        0    1    2    3    4    5    6    7  \n");
	seq_puts(m, "==============================================\n");
	seq_printf(m, "dy_pri  X    %c    X    %c    X    X    X    %c\n",
		   arb_dyn_letter(dma_get_dynamic_priority(1)),
		   arb_dyn_letter(dma_get_dynamic_priority(3)),
		   arb_dyn_letter(dma_get_dynamic_priority(7)));
	seq_puts(m, "==============================================\n");
	seq_puts(m, "pri   ");
	for (ch = 0; ch < ARB_MASTERS; ch++)
		seq_printf(m, "  %c  ", arb_pri_letter(dma_get_priority(ch)));
	seq_puts(m, "\n");
	seq_puts(m, "==============================================\n");
	seq_puts(m, "grant ");
	for (ch = 0; ch < ARB_MASTERS; ch++)
		seq_printf(m, "  %u  ", dma_get_grant_cnt(ch));
	seq_puts(m, "\n");
	seq_puts(m, "==============================================\n");
	return 0;
}

static int dram_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, dram_info_show, NULL);
}

static void dram_info_usage(enum arb_cmd_kind k)
{
	switch (k) {
	case ARB_CMD_PRI:
		pr_info("[channel] [pri:0~2;  0: high, 1: mid, 2: low]\n");
		break;
	case ARB_CMD_DYN_PRI:
		pr_info("[channel] [pri:0~2; 0:disable dynamic pri, 1: mid, 2: high] (channel 1, 3, 7)\n");
		break;
	case ARB_CMD_GRANT:
		pr_info("[channel] [grant_cnt:0~15]\n");
		break;
	case ARB_CMD_MONITOR_START:
		pr_info("[monitor_set:0~3] [cahnnel:0~79] [0:W, 1:R, 2:RW]\n");
		break;
	default:
		pr_info("[monitor_set:0~3]\n");
	}
}

static int dram_info_cmd(char *line)
{
	struct arb_cmd c;
	int n, r;
	u64 bytes;

	r = arb_parse(line, &c);
	if (r == -2) {
		dram_info_usage(c.kind);
		return -EINVAL;
	}
	if (r) {
		pr_err("ddr_arb: Invalid CMD\n");
		return -EINVAL;
	}
	switch (c.kind) {
	case ARB_CMD_READ:
		break;
	case ARB_CMD_PRI:
		dma_set_priority(c.a, c.b);
		break;
	case ARB_CMD_DYN_PRI:
		dma_set_dynamic_priority(c.a, c.b);
		break;
	case ARB_CMD_GRANT:
		dma_set_grant_cnt(c.a, c.b);
		break;
	case ARB_CMD_MONITOR_START:
		mutex_lock(&arb_mutex);
		n = c.a;
		if (mons[n].ch >= 0) {
			mutex_unlock(&arb_mutex);
			pr_err("ddr_arb: DBGUT_WR_DMA_MONITOR_START_TWICE\n");
			return -EBUSY;
		}
		dma_enable_monitor(n, (struct dma_monitor_config){ .ch = c.b, .rw = c.c });
		mons[n].last = 0;
		mons[n].total = 0;
		mons[n].ch = c.b;
		mutex_unlock(&arb_mutex);
		break;
	case ARB_CMD_MONITOR_STOP:
		mutex_lock(&arb_mutex);
		n = c.a;
		if (mons[n].ch < 0) {
			mutex_unlock(&arb_mutex);
			pr_err("ddr_arb: DBGUT_WR_DMA_USAGE_ALREADY_STOPED\n");
			return -EINVAL;
		}
		r = mons[n].ch;
		bytes = mon_release(n);
		mutex_unlock(&arb_mutex);
		pr_info("monitor %d, channel %d, total access %llu Bytes\n", n, r, bytes);
		break;
	case ARB_CMD_MON_START:
		return mau_ch_mon_start(c.a, 2, 0) ? -EINVAL : 0;
	case ARB_CMD_MON_STOP:
		pr_info("CPU %llu bytes\n", mau_ch_mon_stop(c.a, 0));
		break;
	}
	return 0;
}

static ssize_t dram_info_write(struct file *file, const char __user *buf,
			       size_t len, loff_t *ppos)
{
	char line[128];
	int r;

	if (len >= sizeof(line)) {
		pr_err("ddr_arb: Command length is too long!\n");
		return -EINVAL;
	}
	if (copy_from_user(line, buf, len))
		return -EFAULT;
	line[len] = '\0';
	r = dram_info_cmd(line);
	return r ? r : len;
}

static const struct file_operations dram_info_fops = {
	.owner = THIS_MODULE,
	.open = dram_info_open,
	.read = seq_read,
	.write = dram_info_write,
	.llseek = seq_lseek,
	.release = single_release,
};

/* ---- /proc/nvt_drv_sys/dram_protect, dram_heavyload ---------------------------- */

static int dram_protect_show(struct seq_file *m, void *v)
{
	seq_puts(m, "w start [set 0~4:IN, 5:OUT] [channel:0~79] [level 0:WP, 1:WD, 2:RP, 3:RD] "
		 "[start address(phys):64W align] [size:64W align]\n");
	seq_puts(m, "w stop [set 0~4:IN, 5:OUT]\n");
	return 0;
}

static int dram_protect_open(struct inode *inode, struct file *file)
{
	return single_open(file, dram_protect_show, NULL);
}

static ssize_t dram_protect_write(struct file *file, const char __user *buf,
				  size_t len, loff_t *ppos)
{
	char line[128];
	unsigned int set, ch, level, start, size;
	struct arb_wp_attr a;
	char op[8];

	if (len >= sizeof(line))
		return -EINVAL;
	if (copy_from_user(line, buf, len))
		return -EFAULT;
	line[len] = '\0';
	if (sscanf(line, "w %7s %u", op, &set) != 2 || set >= ARB_WP_SETS)
		goto usage;
	if (!strcmp(op, "stop")) {
		arb_disable_wp(0, set);
		return len;
	}
	if (strcmp(op, "start") ||
	    sscanf(line, "w start %u %u %u %x %x", &set, &ch, &level, &start, &size) != 5 ||
	    ch >= ARB_DMA_CHANNELS || level > 3)
		goto usage;
	memset(&a, 0, sizeof(a));
	a.mask[ch / 8] |= BIT(ch % 8);
	if (ch >= 64)
		a.mask[0] |= 0x20;	/* the level-3 group (master 0 channel 5) */
	a.level = level;
	a.start = start;
	a.size = size;
	arb_enable_wp(0, set, &a);
	return len;
usage:
	pr_info("[set 0~4:IN, 5:OUT] [channel:0~79] [level 0:WP, 1:WD, 2:RP, 3:RD] "
		"[start address(phys):64W align] [size:64W align]\n");
	return -EINVAL;
}

static const struct file_operations dram_protect_fops = {
	.owner = THIS_MODULE,
	.open = dram_protect_open,
	.read = seq_read,
	.write = dram_protect_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static int dram_heavyload_show(struct seq_file *m, void *v)
{
	seq_puts(m, "DRAM HEAVYLOAD IS NOT START\n");
	return 0;
}

static int dram_heavyload_open(struct inode *inode, struct file *file)
{
	return single_open(file, dram_heavyload_show, NULL);
}

static ssize_t dram_heavyload_write(struct file *file, const char __user *buf,
				    size_t len, loff_t *ppos)
{
	pr_info("ddr_arb: the DRAM heavy-load generator is not supported by open_ddr_arb\n");
	return -EOPNOTSUPP;
}

static const struct file_operations dram_heavyload_fops = {
	.owner = THIS_MODULE,
	.open = dram_heavyload_open,
	.read = seq_read,
	.write = dram_heavyload_write,
	.llseek = seq_lseek,
	.release = single_release,
};

/* ---- /dev/nvt_ddr_arb0 ---------------------------------------------------- */

/* the SDK's MON_INFO (ddr_arb_ioctl.h) */
struct arb_mon_info {
	int ch;
	int rw;
	int dram;
	u64 count;
};

#define DDR_IOC_MON_START	_IOWR('M', 7, void *)	/* 0xc0044d07 */
#define DDR_IOC_MON_STOP	_IOWR('M', 8, void *)	/* 0xc0044d08 */

static long arb_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct arb_mon_info mi;

	if (cmd != DDR_IOC_MON_START && cmd != DDR_IOC_MON_STOP)
		return -ENOTTY;
	if (copy_from_user(&mi, (void __user *)arg, sizeof(mi)))
		return -EFAULT;
	if (cmd == DDR_IOC_MON_START)
		return mau_ch_mon_start(mi.ch, mi.rw, mi.dram) ? -EINVAL : 0;
	mi.count = mau_ch_mon_stop(mi.ch, mi.dram);
	return copy_to_user((void __user *)arg, &mi, sizeof(mi)) ? -EFAULT : 0;
}

static int arb_dev_open(struct inode *inode, struct file *file)
{
	return 0;
}

static const struct file_operations arb_fops = {
	.owner = THIS_MODULE,
	.open = arb_dev_open,
	.unlocked_ioctl = arb_ioctl,
	.llseek = no_llseek,
};

/* ---- platform driver ------------------------------------------------------- */

static void arb_proc_remove(void)
{
	if (proc_root)
		proc_remove(proc_root);
	proc_root = NULL;
}

static int arb_proc_init(void)
{
	proc_root = proc_mkdir("nvt_drv_sys", NULL);
	if (!proc_root) {
		pr_err("ddr_arb: failed to create Module root\n");
		return -ENOMEM;
	}
	if (!proc_create("dram_info", 0644, proc_root, &dram_info_fops) ||
	    !proc_create("dram_heavyload", 0644, proc_root, &dram_heavyload_fops) ||
	    !proc_create("dram_protect", 0644, proc_root, &dram_protect_fops)) {
		arb_proc_remove();
		return -ENOMEM;
	}
	return 0;
}

static void arb_dev_remove(void)
{
	if (arb_class) {
		device_destroy(arb_class, arb_devt);
		class_destroy(arb_class);
		arb_class = NULL;
	}
	if (arb_devt) {
		cdev_del(&arb_cdev);
		unregister_chrdev_region(arb_devt, 1);
		arb_devt = 0;
	}
}

static int arb_dev_init(void)
{
	struct device *d;
	int r;

	r = alloc_chrdev_region(&arb_devt, 0, 1, DRV_NAME);
	if (r)
		return r;
	cdev_init(&arb_cdev, &arb_fops);
	arb_cdev.owner = THIS_MODULE;
	r = cdev_add(&arb_cdev, arb_devt, 1);
	if (r) {
		unregister_chrdev_region(arb_devt, 1);
		arb_devt = 0;
		return r;
	}
	arb_class = class_create(THIS_MODULE, DRV_NAME);
	if (IS_ERR(arb_class)) {
		r = PTR_ERR(arb_class);
		arb_class = NULL;
		arb_dev_remove();
		return r;
	}
	d = device_create(arb_class, NULL, arb_devt, NULL, DRV_NAME "%d", 0);
	if (IS_ERR(d)) {
		arb_dev_remove();
		return PTR_ERR(d);
	}
	return 0;
}

static int arb_probe(struct platform_device *pdev)
{
	struct resource *res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	int n, r;

	if (!res)
		return -ENODEV;
	arb_base = devm_ioremap(&pdev->dev, res->start, resource_size(res));
	if (!arb_base)
		return -ENOMEM;
	cg_base = ioremap(CG_BASE, 0x200);
	for (n = 0; n < ARB_MONITORS; n++)
		mons[n].ch = -1;

	n = platform_get_irq(pdev, 0);
	if (n >= 0 && !devm_request_irq(&pdev->dev, n, arb_isr, 0, "ARB_INT", NULL))
		arb_irq = n;
	arb_open();

	r = arb_proc_init();
	if (r)
		goto err;
	r = arb_dev_init();
	if (r)
		goto err_proc;
	dev_info(&pdev->dev, "open ddr_arb, arbiter at %pa, irq %d\n", &res->start, arb_irq);
	return 0;

err_proc:
	arb_proc_remove();
err:
	if (cg_base)
		iounmap(cg_base);
	cg_base = NULL;
	arb_base = NULL;
	return r;
}

static int arb_remove(struct platform_device *pdev)
{
	int n;

	arb_dev_remove();
	arb_proc_remove();
	for (n = 0; n < ARB_MONITORS; n++)
		dma_disable_monitor(n);
	wr(MAU_INT_ENABLE, 0);
	if (arb_irq >= 0)
		devm_free_irq(&pdev->dev, arb_irq, NULL);
	arb_irq = -1;
	if (cg_base)
		iounmap(cg_base);
	cg_base = NULL;
	arb_base = NULL;
	return 0;
}

static const struct of_device_id arb_of_match[] = {
	{ .compatible = "nvt,nvt_arb" },
	{ }
};
MODULE_DEVICE_TABLE(of, arb_of_match);

static struct platform_driver arb_driver = {
	.probe = arb_probe,
	.remove = arb_remove,
	.driver = {
		.name = "nvt_arb",
		.of_match_table = arb_of_match,
	},
};
module_platform_driver(arb_driver);

MODULE_DESCRIPTION("NA51068 DDR arbiter: priorities, monitors, protection (open ddr_arb)");
MODULE_LICENSE("GPL");
MODULE_VERSION("v1.1");
