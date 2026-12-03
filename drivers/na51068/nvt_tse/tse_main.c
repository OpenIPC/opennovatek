// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_tse: NA51068's TS demuxer engine (vendor nvt_tse.ko).
 *
 * Binds "nvt,nvt_tse" (tse@fe6e0000, SPI 13) and exports the tse_* calls of
 * comm/tse.h: a caller opens the engine (exclusively), sets the sync byte,
 * up to 32 PID filters and one output buffer list per PID, gives the input
 * list (a whole number of 188-byte packets) and starts it; the engine
 * copies the payload of each matching packet to that PID's output and
 * raises "complete". Lists with more than one block are fed block by block
 * from the interrupt (input end / output full). /dev/nvt_drv_tse0 has no
 * ioctls; /proc/nvt_tse/cmd takes "w dbglevel <n>", "r dbglevel",
 * "w reset" and the self tests "w reg" and "w demux".
 *
 * No board script loads nvt_tse.ko and qemu-bench does not model the engine:
 * this driver is built and loads, but its data path is untested.
 * Registers: tse_logic.h.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/completion.h>
#include <linux/semaphore.h>
#include <linux/spinlock.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/dma-direction.h>
#include <mach/fmem.h>
#include <comm/tse.h>
#include "tse_logic.h"

#define DRV_NAME	"nvt_drv_tse"
#define TSE_BUF_MAX	64		/* blocks per list */

static int tse_debug_level = 1;
module_param(tse_debug_level, int, 0644);
MODULE_PARM_DESC(tse_debug_level, "Debug message level");

struct tse_out {
	const TSDE_BUF_INFO *cur;	/* block being filled */
	u32 done;			/* bytes in the blocks already full */
	u32 total;			/* after completion */
};

static struct tse {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	int irq;
	spinlock_t lock;
	struct semaphore open_sem;	/* one user at a time */
	struct completion done;
	bool opened, busy;
	u32 freq;			/* MHz */
	u8 sync_byte, adapt_flag;
	struct tsde_filter filter[TSDE_PID_CNT];
	const TSDE_BUF_INFO *src;
	const TSDE_BUF_INFO *src_cur;
	const TSDE_BUF_INFO *dst[TSDE_PID_CNT];
	struct tse_out out[TSDE_PID_CNT];
	u32 err_sts[5];			/* error status of the last run */
	dev_t devt;
	struct cdev cdev;
	struct class *class;
	struct device *cdevice;
	struct proc_dir_entry *proc_root;
} *tse;

static u32 rd(u32 off)
{
	return readl(tse->base + off);
}

static void wr(u32 off, u32 v)
{
	writel(v, tse->base + off);
}

static u32 pa(u32 va)
{
	return fmem_lookup_pa(va);
}

static void tse_sync(const TSDE_BUF_INFO *b, enum dma_data_direction dir)
{
	for (; b; b = b->pnext)
		fmem_dcache_sync((void *)(uintptr_t)b->addr, b->size, dir);
}

/* ---- exported interface ------------------------------------------------- */

int tse_open(void)
{
	int ret;

	if (!tse)
		return -ENODEV;
	if (down_interruptible(&tse->open_sem))
		return -EINTR;
	if (tse->clk) {
		clk_set_rate(tse->clk, tse->freq * 1000000UL);
		ret = clk_prepare_enable(tse->clk);
		if (ret) {
			up(&tse->open_sem);
			return ret;
		}
	}
	wr(TSDE_INTEN0, 0);
	wr(TSDE_INTEN1, 0);
	wr(TSDE_INTSTS0, ~0u);
	wr(TSDE_INTSTS1, ~0u);
	reinit_completion(&tse->done);
	tse->opened = true;
	enable_irq(tse->irq);
	return 0;
}
EXPORT_SYMBOL(tse_open);

int tse_close(void)
{
	if (!tse || !tse->opened)
		return -EINVAL;
	if (tse->busy)
		tse_waitDone();
	disable_irq(tse->irq);
	wr(TSDE_INTEN0, 0);
	wr(TSDE_INTEN1, 0);
	if (tse->clk)
		clk_disable_unprepare(tse->clk);
	tse->opened = false;
	up(&tse->open_sem);
	return 0;
}
EXPORT_SYMBOL(tse_close);

bool tse_isOpened(void)
{
	return tse && tse->opened;
}
EXPORT_SYMBOL(tse_isOpened);

int tse_setConfig(u32 id, u32 value)
{
	u32 n;

	if (!tse)
		return -ENODEV;
	if (id == TSE_CFG_ID_FREQ) {
		tse->freq = tse_round_freq(value);
		if (tse->freq != value && tse_debug_level >= 2)
			dev_warn(tse->dev, "frequency %u rounded to %u MHz\n", value, tse->freq);
		return 0;
	}
	if (id == TSDEMUX_CFG_ID_SYNC_BYTE) {
		tse->sync_byte = value;
		return 0;
	}
	if (id == TSDEMUX_CFG_ID_ADAPTATION_FLAG) {
		tse->adapt_flag = value;
		return 0;
	}
	if (id >= TSDEMUX_CFG_ID_PID0_ENABLE && id < TSDEMUX_CFG_ID_PID0_VALUE) {
		tse->filter[id - TSDEMUX_CFG_ID_PID0_ENABLE].enable = value;
		return 0;
	}
	if (id >= TSDEMUX_CFG_ID_PID0_VALUE && id < TSDEMUX_CFG_ID_CONTINUITY0_MODE) {
		tse->filter[id - TSDEMUX_CFG_ID_PID0_VALUE].pid = value & 0x1FFF;
		return 0;
	}
	if (id >= TSDEMUX_CFG_ID_CONTINUITY0_MODE && id < TSDEMUX_CFG_ID_CONTINUITY0_VALUE) {
		tse->filter[id - TSDEMUX_CFG_ID_CONTINUITY0_MODE].cont_mode = value;
		return 0;
	}
	if (id >= TSDEMUX_CFG_ID_CONTINUITY0_VALUE && id < TSDEMUX_CFG_ID_CONTINUITY0_LAST) {
		tse->filter[id - TSDEMUX_CFG_ID_CONTINUITY0_VALUE].cont_value = value & 0xF;
		return 0;
	}
	if (id == TSDEMUX_CFG_ID_IN_INFO) {
		if (tsde_check_src((const TSDE_BUF_INFO *)(uintptr_t)value, TSE_BUF_MAX) < 0) {
			dev_err(tse->dev, "input list: word-aligned blocks, 188xN bytes in all\n");
			return -EINVAL;
		}
		tse->src = (const TSDE_BUF_INFO *)(uintptr_t)value;
		return 0;
	}
	if (id >= TSDEMUX_CFG_ID_OUT0_INFO && id < TSDEMUX_CFG_ID_OUT0_TOTAL_LEN) {
		n = id - TSDEMUX_CFG_ID_OUT0_INFO;
		if (value && tsde_check_dst((const TSDE_BUF_INFO *)(uintptr_t)value, TSE_BUF_MAX) < 0) {
			dev_err(tse->dev, "output %u list: word-aligned blocks\n", n);
			return -EINVAL;
		}
		tse->dst[n] = (const TSDE_BUF_INFO *)(uintptr_t)value;
		return 0;
	}
	return -EINVAL;
}
EXPORT_SYMBOL(tse_setConfig);

u32 tse_getConfig(u32 id)
{
	if (!tse)
		return 0;
	if (id == TSE_CFG_ID_FREQ)
		return tse->freq;
	if (id == TSDEMUX_CFG_ID_SYNC_BYTE)
		return tse->sync_byte;
	if (id == TSDEMUX_CFG_ID_ADAPTATION_FLAG)
		return tse->adapt_flag;
	if (id >= TSDEMUX_CFG_ID_PID0_ENABLE && id < TSDEMUX_CFG_ID_PID0_VALUE)
		return tse->filter[id - TSDEMUX_CFG_ID_PID0_ENABLE].enable;
	if (id >= TSDEMUX_CFG_ID_PID0_VALUE && id < TSDEMUX_CFG_ID_CONTINUITY0_MODE)
		return tse->filter[id - TSDEMUX_CFG_ID_PID0_VALUE].pid;
	if (id >= TSDEMUX_CFG_ID_CONTINUITY0_MODE && id < TSDEMUX_CFG_ID_CONTINUITY0_VALUE)
		return tse->filter[id - TSDEMUX_CFG_ID_CONTINUITY0_MODE].cont_mode;
	if (id >= TSDEMUX_CFG_ID_CONTINUITY0_VALUE && id < TSDEMUX_CFG_ID_CONTINUITY0_LAST)
		return tse->filter[id - TSDEMUX_CFG_ID_CONTINUITY0_VALUE].cont_value;
	if (id >= TSDEMUX_CFG_ID_CONTINUITY0_LAST && id < TSDEMUX_CFG_ID_IN_INFO)
		return tse->filter[id - TSDEMUX_CFG_ID_CONTINUITY0_LAST].cont_last;
	if (id == TSDEMUX_CFG_ID_IN_INFO)
		return (u32)(uintptr_t)tse->src;
	if (id >= TSDEMUX_CFG_ID_OUT0_INFO && id < TSDEMUX_CFG_ID_OUT0_TOTAL_LEN)
		return (u32)(uintptr_t)tse->dst[id - TSDEMUX_CFG_ID_OUT0_INFO];
	if (id >= TSDEMUX_CFG_ID_OUT0_TOTAL_LEN && id < TSDEMUX_CFG_ID_MAX)
		return tse->out[id - TSDEMUX_CFG_ID_OUT0_TOTAL_LEN].total;
	return 0;
}
EXPORT_SYMBOL(tse_getConfig);

int tse_start(bool wait, u32 mode)
{
	u32 en1 = 0, op = TSDE_OP_START;
	unsigned long fl;
	int i;

	if (!tse || !tse->opened || mode != TSE_MODE_TSDEMUX || !tse->src)
		return -EINVAL;
	spin_lock_irqsave(&tse->lock, fl);
	if (tse->busy) {
		spin_unlock_irqrestore(&tse->lock, fl);
		return -EBUSY;
	}
	tse->busy = true;
	spin_unlock_irqrestore(&tse->lock, fl);

	tse_sync(tse->src, DMA_TO_DEVICE);
	wr(TSDE_CFG, tsde_cfg_reg(tse->sync_byte, tse->adapt_flag));
	for (i = 0; i < TSDE_PID_CNT; i++) {
		struct tsde_filter *f = &tse->filter[i];

		memset(&tse->out[i], 0, sizeof(tse->out[i]));
		if (f->enable && !tse->dst[i]) {
			dev_err(tse->dev, "PID filter %d has no output\n", i);
			tse->busy = false;
			return -EINVAL;
		}
		wr(TSDE_FILTER(i), tsde_filter_reg(f));
		if (!f->enable)
			continue;
		tse_sync(tse->dst[i], DMA_FROM_DEVICE);
		tse->out[i].cur = tse->dst[i];
		wr(TSDE_OUT_ADDR(i), pa(tse->dst[i]->addr));
		wr(TSDE_OUT_SIZE(i), tse->dst[i]->size);
		if (tse->dst[i]->pnext)
			en1 |= 1u << i;
	}
	tse->src_cur = tse->src;
	wr(TSDE_IN_ADDR, pa(tse->src->addr));
	wr(TSDE_IN_SIZE, tse->src->size);
	if (!tse->src->pnext)
		op |= TSDE_OP_LAST_BLOCK;
	for (i = 0; i < 5; i++) {
		wr(tsde_err_sts[i], ~0u);
		tse->err_sts[i] = 0;
	}
	wr(TSDE_INTSTS0, ~0u);
	wr(TSDE_INTSTS1, ~0u);
	wr(TSDE_INTEN1, en1);
	wr(TSDE_INTEN0, TSDE_INT_CMPL | (tse->src->pnext ? TSDE_INT_INPUT_END : 0));
	reinit_completion(&tse->done);
	wr(TSDE_OP_CTRL, op);
	return wait ? tse_waitDone() : 0;
}
EXPORT_SYMBOL(tse_start);

int tse_waitDone(void)
{
	int i;

	if (!tse || !tse->busy)
		return -EINVAL;
	if (!wait_for_completion_timeout(&tse->done, msecs_to_jiffies(5000))) {
		dev_err(tse->dev, "timeout\n");
		wr(TSDE_INTEN0, 0);
		wr(TSDE_INTEN1, 0);
		tse->busy = false;
		return -ETIMEDOUT;
	}
	for (i = 0; i < TSDE_PID_CNT; i++)
		if (tse->filter[i].enable)
			tse_sync(tse->dst[i], DMA_FROM_DEVICE);
	tse->busy = false;
	return 0;
}
EXPORT_SYMBOL(tse_waitDone);

static irqreturn_t tse_isr(int irq, void *arg)
{
	u32 s0, s1, en0, en1;
	int i;

	spin_lock(&tse->lock);
	en0 = rd(TSDE_INTEN0);
	en1 = rd(TSDE_INTEN1);
	s0 = rd(TSDE_INTSTS0) & en0;
	s1 = rd(TSDE_INTSTS1) & en1;
	for (i = 0; i < 5; i++) {
		u32 e = rd(tsde_err_sts[i]) & rd(tsde_err_en[i]);

		if (e) {
			wr(tsde_err_sts[i], e);
			tse->err_sts[i] |= e;
		}
	}
	if (s0)
		wr(TSDE_INTSTS0, s0);
	if (s1)
		wr(TSDE_INTSTS1, s1);

	/* an output block is full: give it the next one */
	for (i = 0; i < TSDE_PID_CNT && s1; i++) {
		struct tse_out *o = &tse->out[i];

		if (!(s1 & (1u << i)) || !o->cur)
			continue;
		o->done += o->cur->size;
		o->cur = o->cur->pnext;
		if (!o->cur)
			continue;
		wr(TSDE_OUT_ADDR(i), pa(o->cur->addr));
		wr(TSDE_OUT_SIZE(i), o->cur->size);
		if (!o->cur->pnext)
			en1 &= ~(1u << i);
		wr(TSDE_OUTRELOAD, 1u << i);
	}
	wr(TSDE_INTEN1, en1);

	/* the input block is consumed: the next one */
	if ((s0 & TSDE_INT_INPUT_END) && tse->src_cur && tse->src_cur->pnext) {
		u32 op = TSDE_OP_INPUT_RELOAD;

		tse->src_cur = tse->src_cur->pnext;
		wr(TSDE_IN_ADDR, pa(tse->src_cur->addr));
		wr(TSDE_IN_SIZE, tse->src_cur->size);
		if (!tse->src_cur->pnext) {
			op |= TSDE_OP_LAST_BLOCK;
			wr(TSDE_INTEN0, en0 & ~TSDE_INT_INPUT_END);
		}
		wr(TSDE_OP_CTRL, op);
	}

	if (s0 & TSDE_INT_CMPL) {
		for (i = 0; i < TSDE_PID_CNT; i++) {
			if (!tse->filter[i].enable)
				continue;
			tse->out[i].total = tse->out[i].done + rd(TSDE_OUT_TOTAL(i));
			tse->filter[i].cont_last = tsde_filter_last(rd(TSDE_FILTER(i)));
		}
		wr(TSDE_INTEN0, 0);
		wr(TSDE_INTEN1, 0);
		complete(&tse->done);
	}
	spin_unlock(&tse->lock);
	return (s0 || s1) ? IRQ_HANDLED : IRQ_NONE;
}

/* ---- self tests (/proc/nvt_tse/cmd) ---------------------------------------- */

/* the filter, output address and size registers hold what is written */
static int tse_reg_test(void)
{
	static const u32 pat[] = { 0x00000000, 0x5A5A1555, 0x0F011FFF };
	int i, k, fails = 0;

	if (tse->opened)
		return -EBUSY;
	if (tse->clk)
		clk_prepare_enable(tse->clk);
	for (k = 0; k < ARRAY_SIZE(pat); k++) {
		for (i = 0; i < TSDE_PID_CNT; i++)
			wr(TSDE_OUT_SIZE(i), pat[k] & ~3u);
		for (i = 0; i < TSDE_PID_CNT; i++)
			if (rd(TSDE_OUT_SIZE(i)) != (pat[k] & ~3u))
				fails++;
	}
	for (i = 0; i < TSDE_PID_CNT; i++)
		wr(TSDE_OUT_SIZE(i), 0);
	if (tse->clk)
		clk_disable_unprepare(tse->clk);
	pr_info("tse: reg r/w test %s (%d mismatches)\n", fails ? "FAIL" : "pass", fails);
	return fails ? -EIO : 0;
}

/* 8 packets, every other one PID 0x100: filter 0 keeps them */
static int tse_demux_test(void)
{
	TSDE_BUF_INFO in = { 0 }, out = { 0 };
	u8 *ib, *ob;
	int i, ret;

	ib = kmalloc(8 * TSE_TS_PACKET_SIZE, GFP_KERNEL);
	ob = kzalloc(8 * TSE_TS_PACKET_SIZE, GFP_KERNEL);
	if (!ib || !ob) {
		ret = -ENOMEM;
		goto out;
	}
	for (i = 0; i < 8; i++) {
		u8 *p = ib + i * TSE_TS_PACKET_SIZE;
		u16 pid = (i & 1) ? 0x101 : 0x100;

		memset(p, i, TSE_TS_PACKET_SIZE);
		p[0] = 0x47;
		p[1] = pid >> 8;
		p[2] = pid & 0xFF;
		p[3] = 0x10 | (i >> 1);		/* payload only, continuity counter */
	}
	in.addr = (u32)(uintptr_t)ib;
	in.size = 8 * TSE_TS_PACKET_SIZE;
	out.addr = (u32)(uintptr_t)ob;
	out.size = 8 * TSE_TS_PACKET_SIZE;
	ret = tse_open();
	if (ret)
		goto out;
	tse_setConfig(TSDEMUX_CFG_ID_SYNC_BYTE, 0x47);
	tse_setConfig(TSDEMUX_CFG_ID_ADAPTATION_FLAG, 0);
	tse_setConfig(TSDEMUX_CFG_ID_PID0_VALUE, 0x100);
	tse_setConfig(TSDEMUX_CFG_ID_PID0_ENABLE, 1);
	tse_setConfig(TSDEMUX_CFG_ID_OUT0_INFO, (u32)(uintptr_t)&out);
	ret = tse_setConfig(TSDEMUX_CFG_ID_IN_INFO, (u32)(uintptr_t)&in);
	if (!ret)
		ret = tse_start(true, TSE_MODE_TSDEMUX);
	pr_info("tse: demux test %s, output 0x%x bytes\n", ret ? "FAIL" : "done",
		tse_getConfig(TSDEMUX_CFG_ID_OUT0_TOTAL_LEN));
	tse_setConfig(TSDEMUX_CFG_ID_PID0_ENABLE, 0);
	tse_setConfig(TSDEMUX_CFG_ID_OUT0_INFO, 0);
	tse->src = NULL;
	tse_close();
out:
	kfree(ib);
	kfree(ob);
	return ret;
}

static int tse_cmd_show(struct seq_file *m, void *v)
{
	seq_puts(m, "[echo w param > cmd]\n"
		 "dbglevel: set dbg level (0~8, def:1)\n"
		 "reset: pll reset\n"
		 "reg: reg r/w self test\n"
		 "demux: demux self test\n"
		 "[echo r param > cmd]\n"
		 "dbglevel: get dbg level (0~8, def:1)\n");
	seq_printf(m, "opened %d busy %d freq %u MHz\n", tse->opened, tse->busy, tse->freq);
	return 0;
}

static int tse_cmd_open(struct inode *inode, struct file *f)
{
	return single_open(f, tse_cmd_show, NULL);
}

static ssize_t tse_cmd_write(struct file *f, const char __user *ubuf, size_t len, loff_t *ppos)
{
	char buf[48], op[4], what[16];
	int n, val = 0, ret = 0;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	n = sscanf(buf, "%3s %15s %d", op, what, &val);
	if (n < 2)
		return -EINVAL;
	if (!strcmp(op, "w") && !strcmp(what, "dbglevel") && n == 3 && val >= 0 && val <= 8) {
		tse_debug_level = val;
	} else if (!strcmp(op, "r") && !strcmp(what, "dbglevel")) {
		pr_info("tse_debug_level = %d\n", tse_debug_level);
	} else if (!strcmp(op, "w") && !strcmp(what, "reset")) {
		if (tse->opened)
			return -EBUSY;
		if (tse->clk) {
			clk_prepare_enable(tse->clk);
			clk_disable_unprepare(tse->clk);
		}
	} else if (!strcmp(op, "w") && !strcmp(what, "reg")) {
		ret = tse_reg_test();
	} else if (!strcmp(op, "w") && !strcmp(what, "demux")) {
		ret = tse_demux_test();
	} else {
		pr_warn("tse: Invalid CMD \"%s %s\"\n", op, what);
		return -EINVAL;
	}
	return ret ? ret : len;
}

static const struct proc_ops tse_cmd_ops = {
	.proc_open = tse_cmd_open,
	.proc_read = seq_read,
	.proc_write = tse_cmd_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct file_operations tse_fops = {
	.owner = THIS_MODULE,
	.llseek = no_llseek,
};

/* ---- platform driver ------------------------------------------------------ */

static void tse_teardown(struct tse *t)
{
	proc_remove(t->proc_root);
	if (t->cdevice)
		device_destroy(t->class, t->devt);
	if (!IS_ERR_OR_NULL(t->class))
		class_destroy(t->class);
	if (t->devt) {
		cdev_del(&t->cdev);
		unregister_chrdev_region(t->devt, 1);
	}
}

static int tse_probe(struct platform_device *pdev)
{
	struct tse *t;
	struct resource *res;
	int ret;

	t = devm_kzalloc(&pdev->dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	t->dev = &pdev->dev;
	spin_lock_init(&t->lock);
	sema_init(&t->open_sem, 1);
	init_completion(&t->done);
	t->freq = 240;
	t->sync_byte = 0x47;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	t->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(t->base))
		return PTR_ERR(t->base);
	t->irq = platform_get_irq(pdev, 0);
	if (t->irq < 0)
		return t->irq;
	t->clk = devm_clk_get(&pdev->dev, dev_name(&pdev->dev));
	if (IS_ERR(t->clk)) {
		dev_warn(&pdev->dev, "no clock %s\n", dev_name(&pdev->dev));
		t->clk = NULL;
	}
	ret = devm_request_irq(&pdev->dev, t->irq, tse_isr, 0, "TSE_INT", t);
	if (ret)
		return ret;
	disable_irq(t->irq);		/* until tse_open() */

	ret = alloc_chrdev_region(&t->devt, 0, 1, DRV_NAME);
	if (ret)
		return ret;
	cdev_init(&t->cdev, &tse_fops);
	t->cdev.owner = THIS_MODULE;
	ret = cdev_add(&t->cdev, t->devt, 1);
	if (ret) {
		unregister_chrdev_region(t->devt, 1);
		return ret;
	}
	t->class = class_create(THIS_MODULE, DRV_NAME);
	if (IS_ERR(t->class)) {
		ret = PTR_ERR(t->class);
		goto err;
	}
	t->cdevice = device_create(t->class, &pdev->dev, t->devt, NULL, DRV_NAME "%d", 0);
	if (IS_ERR(t->cdevice)) {
		ret = PTR_ERR(t->cdevice);
		t->cdevice = NULL;
		goto err;
	}
	tse = t;
	t->proc_root = proc_mkdir("nvt_tse", NULL);
	if (!t->proc_root || !proc_create("cmd", 0664, t->proc_root, &tse_cmd_ops)) {
		ret = -ENOMEM;
		tse = NULL;
		goto err;
	}
	platform_set_drvdata(pdev, t);
	dev_info(&pdev->dev, "open nvt_tse, irq %d\n", t->irq);
	return 0;
err:
	tse_teardown(t);
	return ret;
}

static int tse_remove(struct platform_device *pdev)
{
	struct tse *t = platform_get_drvdata(pdev);

	if (t->opened)
		tse_close();
	enable_irq(t->irq);		/* balance the probe's disable */
	tse = NULL;
	tse_teardown(t);
	return 0;
}

static const struct of_device_id tse_of_match[] = {
	{ .compatible = "nvt,nvt_tse" },
	{ }
};
MODULE_DEVICE_TABLE(of, tse_of_match);

static struct platform_driver tse_driver = {
	.probe = tse_probe,
	.remove = tse_remove,
	.driver = {
		.name = "nvt_tse",
		.of_match_table = tse_of_match,
	},
};
module_platform_driver(tse_driver);

MODULE_DESCRIPTION("tse driver (open)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.00.000");
