// SPDX-License-Identifier: GPL-2.0
/*
 * open_dei321_drv: the NA51068 DEI321 deinterlacer ("nvt,dei321",
 * dei321@fd800000, SPI 18), vendor kdrv_videoprocess/dei321/dei321_drv.ko
 * 0.3.7. kflow_di hands it lists of jobs (kdrv_dei321_trigger); each list
 * runs as one link list in coherent memory, one block of commands per job
 * joined by "next" commands, the last ending the list. The list-done
 * interrupt completes the list (job_status DONE, or FIRE_FAIL when the
 * engine reported an error or did not answer within a second) and calls
 * its callback; the next queued list is fired then.
 *
 * Registers and list format: dei321_logic.h, docs/dei321.md.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include "dei321_logic.h"

#define DEI321_VERSION		"0.3.7"
#define DEI321_NAME		"kdrv_dei321"
#define DEI321_BLK_SIZE		512	/* one job's commands, DEI321_JOB_CMDS * 8 = 464 */
#define DEI321_BLKS		128	/* jobs of one list at most (the vendor: 4) */
#define DEI321_TIMEOUT		(HZ)

static int dbg;
module_param(dbg, int, 0644);
MODULE_PARM_DESC(dbg, "log every list (1)");

static struct {
	struct device *dev;
	void __iomem *base;
	int irq;
	struct clk *mclk, *aclk;
	bool clk_on;
	int gating;			/* /proc gating_en: clocks off when idle */

	u32 *ll;			/* DEI321_BLKS blocks */
	dma_addr_t ll_pa;
	u32 last_ll;			/* /proc reg */

	spinlock_t lock;
	struct vos_list_head queue;	/* job lists (drv_job_list) */
	struct dei321_job_list_s *cur;	/* the list on the engine */
	struct timer_list watchdog;
	bool gone;			/* removing: no new fire */

	struct dei321_util util;
	unsigned long fired, done, errors, timeouts;
} d;

static struct proc_dir_entry *proc_root;

static inline u32 rd(u32 reg)
{
	return readl(d.base + reg);
}

static inline void wr(u32 reg, u32 val)
{
	writel(val, d.base + reg);
}

static void clk_on(void)
{
	if (d.clk_on)
		return;
	if (!IS_ERR_OR_NULL(d.mclk))
		clk_enable(d.mclk);
	if (!IS_ERR_OR_NULL(d.aclk))
		clk_enable(d.aclk);
	d.clk_on = true;
}

static void clk_off(void)
{
	if (!d.clk_on)
		return;
	if (!IS_ERR_OR_NULL(d.aclk))
		clk_disable(d.aclk);
	if (!IS_ERR_OR_NULL(d.mclk))
		clk_disable(d.mclk);
	d.clk_on = false;
}

static void list_status(struct dei321_job_list_s *jl, dei321_job_status_t from,
			dei321_job_status_t to)
{
	struct dei321_config_s *c;

	vos_list_for_each_entry(c, &jl->job_list, config_list)
		if (c->job_status == from || from == STATUS_NONE)
			c->job_status = to;
}

/* build and fire the next queued list; lock held (dropped for a refused list's callback) */
static void fire_next(unsigned long *flags)
{
	struct dei321_job_list_s *jl;
	struct dei321_config_s *c;
	unsigned int n, i, w;
	u32 *blk;

	while (!d.cur && !d.gone && !vos_list_empty(&d.queue)) {
		jl = vos_list_entry(d.queue.next, struct dei321_job_list_s, drv_job_list);
		vos_list_del_init(&jl->drv_job_list);

		n = 0;
		vos_list_for_each_entry(c, &jl->job_list, config_list)
			n++;
		if (!n || n > DEI321_BLKS) {
			dev_err(d.dev, "list of %u jobs refused (1..%d)\n", n, DEI321_BLKS);
			list_status(jl, STATUS_NONE, STATUS_PARAM_FAIL);
			spin_unlock_irqrestore(&d.lock, *flags);
			if (jl->callback)
				jl->callback(jl);
			spin_lock_irqsave(&d.lock, *flags);
			continue;
		}
		i = 0;
		vos_list_for_each_entry(c, &jl->job_list, config_list) {
			blk = d.ll + i * (DEI321_BLK_SIZE / 4);
			dei321_set_formats(c);
			w = dei321_job_cmds(c, blk);
			dei321_job_link(blk + w, ++i < n ? d.ll_pa + i * DEI321_BLK_SIZE : 0);
			c->job_status = STATUS_READY;
		}
		wmb();
		clk_on();
		d.cur = jl;
		d.last_ll = d.ll_pa;
		dei321_util_fire(&d.util, jiffies);
		d.fired++;
		if (dbg)
			dev_info(d.dev, "fire %u jobs at 0x%08x\n", n, (u32)d.ll_pa);
		wr(DEI321_STATUS, DEI321_STS_DONE);	/* clear, as the vendor before each fire */
		wr(DEI321_LLADDR, d.ll_pa);
		wr(DEI321_GLOBAL, DEI321_GLOBAL_LLFIRE);
		mod_timer(&d.watchdog, jiffies + DEI321_TIMEOUT);
	}
}

/* the list on the engine is over; lock held, dropped for the callback */
static void complete_cur(dei321_job_status_t sts, unsigned long *flags)
{
	struct dei321_job_list_s *jl = d.cur;

	d.cur = NULL;
	if (!jl)
		return;
	list_status(jl, STATUS_READY, sts);
	dei321_util_done(&d.util, jiffies, HZ);
	if (sts == STATUS_DONE)
		d.done++;
	else
		d.errors++;
	if (d.gating && vos_list_empty(&d.queue))
		clk_off();
	spin_unlock_irqrestore(&d.lock, *flags);
	if (jl->callback)
		jl->callback(jl);
	spin_lock_irqsave(&d.lock, *flags);
}

/* the engine's error recovery, as the vendor ISR does it */
static void engine_reset(void)
{
	wr(DEI321_STATUS, 0);
	wr(DEI321_GLOBAL, 0x10);
	wr(DEI321_GLOBAL, 0x1);
	wr(DEI321_STATUS, 0);
}

static irqreturn_t dei321_isr(int irq, void *id)
{
	u32 sts = rd(DEI321_STATUS);

	if (!(sts & (DEI321_STS_DONE | DEI321_STS_ERR)))
		return IRQ_NONE;
	return IRQ_WAKE_THREAD;
}

static irqreturn_t dei321_thread(int irq, void *id)
{
	unsigned long flags;
	u32 sts;

	spin_lock_irqsave(&d.lock, flags);
	sts = rd(DEI321_STATUS);
	if (sts & DEI321_STS_ERR) {
		dev_err(d.dev, "DMA / list error, status 0x%x\n", sts);
		engine_reset();
	} else if ((sts & DEI321_STS_DONE) == DEI321_STS_DONE) {
		wr(DEI321_STATUS, sts & DEI321_STS_DONE);
	} else {
		wr(DEI321_STATUS, sts);		/* a frame without its list: wait */
		spin_unlock_irqrestore(&d.lock, flags);
		return IRQ_HANDLED;
	}
	del_timer(&d.watchdog);
	complete_cur(sts & DEI321_STS_ERR ? STATUS_FIRE_FAIL : STATUS_DONE, &flags);
	fire_next(&flags);
	spin_unlock_irqrestore(&d.lock, flags);
	return IRQ_HANDLED;
}

static void dei321_timeout(struct timer_list *t)
{
	unsigned long flags;

	spin_lock_irqsave(&d.lock, flags);
	if (d.cur) {
		dev_err(d.dev, "list at 0x%08x: no interrupt, engine reset\n", d.last_ll);
		d.timeouts++;
		engine_reset();
		complete_cur(STATUS_FIRE_FAIL, &flags);
		fire_next(&flags);
	}
	spin_unlock_irqrestore(&d.lock, flags);
}

int kdrv_dei321_trigger(u32 handle, struct dei321_job_list_s *job_list)
{
	unsigned long flags;

	if (!job_list)
		return -EINVAL;
	spin_lock_irqsave(&d.lock, flags);
	vos_list_add_tail(&job_list->drv_job_list, &d.queue);
	if (!d.base) {			/* no engine: refuse */
		vos_list_del_init(&job_list->drv_job_list);
		list_status(job_list, STATUS_NONE, STATUS_FIRE_FAIL);
		spin_unlock_irqrestore(&d.lock, flags);
		if (job_list->callback)
			job_list->callback(job_list);
		return 0;
	}
	fire_next(&flags);
	spin_unlock_irqrestore(&d.lock, flags);
	return 0;
}
EXPORT_SYMBOL(kdrv_dei321_trigger);

/* ---- /proc/kdrv_dei321 ---- */

static int reg_show(struct seq_file *m, void *v)
{
	seq_printf(m, "The latest ll addr = 0x%x\n", d.last_ll);
	return 0;
}

static int gating_show(struct seq_file *m, void *v)
{
	seq_printf(m, "dei321 clock_gating_en = %d\n", d.gating);
	return 0;
}

static int version_show(struct seq_file *m, void *v)
{
	seq_printf(m, "dei321 drv version: %s\n", DEI321_VERSION);
	return 0;
}

static int util_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	unsigned int u;

	spin_lock_irqsave(&d.lock, flags);
	u = d.util.percent;
	spin_unlock_irqrestore(&d.lock, flags);
	seq_printf(m, "DEI321 drv util: %u\n", u);
	if (dbg)
		seq_printf(m, "lists fired %lu done %lu failed %lu timeouts %lu\n",
			   d.fired, d.done, d.errors, d.timeouts);
	return 0;
}

static ssize_t reg_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	return len;		/* accepted, as the vendor's */
}

static ssize_t gating_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
	char s[16] = "";
	unsigned long flags;
	int v;

	if (copy_from_user(s, buf, min(len, sizeof(s) - 1)))
		return -EFAULT;
	if (kstrtoint(strim(s), 0, &v))
		return -EINVAL;
	spin_lock_irqsave(&d.lock, flags);
	d.gating = v > 1 ? 1 : v;
	if (d.gating && !d.cur && d.base)
		clk_off();
	else if (!d.gating && d.base)
		clk_on();
	spin_unlock_irqrestore(&d.lock, flags);
	return len;
}

#define DEI321_PROC(name, wfn) \
static int name##_open(struct inode *i, struct file *f) \
{ \
	return single_open(f, name##_show, NULL); \
} \
static const struct proc_ops name##_fops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
	.proc_write = wfn, \
}

DEI321_PROC(reg, reg_write);
DEI321_PROC(gating, gating_write);
DEI321_PROC(version, NULL);
DEI321_PROC(util, NULL);

static void proc_init(void)
{
	proc_root = proc_mkdir(DEI321_NAME, NULL);
	if (!proc_root) {
		pr_err("dei321: no /proc/%s\n", DEI321_NAME);
		return;
	}
	proc_create("reg", 0644, proc_root, &reg_fops);
	proc_create("gating_en", 0644, proc_root, &gating_fops);
	proc_create("version", 0444, proc_root, &version_fops);
	proc_create("util", 0444, proc_root, &util_fops);
}

/* ---- platform driver ---- */

static int dei321_probe(struct platform_device *pdev)
{
	struct resource *res;
	int ret;

	if (d.base)
		return -EBUSY;
	d.dev = &pdev->dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	d.irq = platform_get_irq(pdev, 0);
	if (!res || d.irq < 0) {
		dev_err(&pdev->dev, "no registers or interrupt\n");
		return -ENODEV;
	}
	d.base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(d.base)) {
		ret = PTR_ERR(d.base);
		d.base = NULL;
		return ret;
	}
	d.ll = dma_alloc_coherent(&pdev->dev, DEI321_BLKS * DEI321_BLK_SIZE, &d.ll_pa,
				  GFP_KERNEL);
	if (!d.ll) {
		d.base = NULL;
		return -ENOMEM;
	}
	ret = request_threaded_irq(d.irq, dei321_isr, dei321_thread, IRQF_ONESHOT,
				   DEI321_NAME, &d);
	if (ret) {
		dev_err(&pdev->dev, "interrupt %d: %d\n", d.irq, ret);
		dma_free_coherent(&pdev->dev, DEI321_BLKS * DEI321_BLK_SIZE, d.ll, d.ll_pa);
		d.ll = NULL;
		d.base = NULL;
		return ret;
	}
	clk_on();
	wr(DEI321_STATUS, DEI321_STS_DONE);	/* the vendor's probe: clear */
	dev_info(&pdev->dev, "DEI321 IP version 0x%08x, irq %d\n", rd(DEI321_IP_VERSION),
		 d.irq);
	if (d.gating)
		clk_off();
	return 0;
}

static int dei321_remove(struct platform_device *pdev)
{
	unsigned long flags;
	struct dei321_job_list_s *jl;

	spin_lock_irqsave(&d.lock, flags);
	d.gone = true;
	spin_unlock_irqrestore(&d.lock, flags);
	/* the list on the engine finishes, or the watchdog ends it */
	while (READ_ONCE(d.cur))
		msleep(20);
	del_timer_sync(&d.watchdog);
	free_irq(d.irq, &d);
	spin_lock_irqsave(&d.lock, flags);
	while (!vos_list_empty(&d.queue)) {
		jl = vos_list_entry(d.queue.next, struct dei321_job_list_s, drv_job_list);
		vos_list_del_init(&jl->drv_job_list);
		list_status(jl, STATUS_NONE, STATUS_FIRE_FAIL);
		spin_unlock_irqrestore(&d.lock, flags);
		if (jl->callback)
			jl->callback(jl);
		spin_lock_irqsave(&d.lock, flags);
	}
	clk_off();
	d.base = NULL;
	spin_unlock_irqrestore(&d.lock, flags);
	dma_free_coherent(&pdev->dev, DEI321_BLKS * DEI321_BLK_SIZE, d.ll, d.ll_pa);
	d.ll = NULL;
	return 0;
}

static const struct of_device_id dei321_of_match[] = {
	{ .compatible = "nvt,dei321" },
	{ }
};
MODULE_DEVICE_TABLE(of, dei321_of_match);

static struct platform_driver dei321_driver = {
	.probe = dei321_probe,
	.remove = dei321_remove,
	.driver = {
		.name = DEI321_NAME,
		.of_match_table = dei321_of_match,
	},
};

static int __init dei321_init(void)
{
	struct clk *pll1;
	int ret;

	spin_lock_init(&d.lock);
	VOS_INIT_LIST_HEAD(&d.queue);
	timer_setup(&d.watchdog, dei321_timeout, 0);
	d.gating = 1;
	/* the vendor's clocks: dei_mclk from pll1, and dei_aclk */
	d.mclk = clk_get(NULL, "dei_mclk");
	if (!IS_ERR(d.mclk)) {
		pll1 = clk_get(NULL, "pll1");
		if (!IS_ERR(pll1)) {
			clk_set_parent(d.mclk, pll1);
			clk_put(pll1);
		}
		clk_prepare(d.mclk);
	} else {
		pr_warn("dei321: no dei_mclk clock (%ld)\n", PTR_ERR(d.mclk));
	}
	d.aclk = clk_get(NULL, "dei_aclk");
	if (!IS_ERR(d.aclk))
		clk_prepare(d.aclk);
	else
		pr_warn("dei321: no dei_aclk clock (%ld)\n", PTR_ERR(d.aclk));

	ret = platform_driver_register(&dei321_driver);
	if (ret) {
		pr_err("dei321: platform driver: %d\n", ret);
		goto err;
	}
	proc_init();
	pr_info("dei321 drv version: %s\n", DEI321_VERSION);
	return 0;
err:
	if (!IS_ERR(d.aclk)) {
		clk_unprepare(d.aclk);
		clk_put(d.aclk);
	}
	if (!IS_ERR(d.mclk)) {
		clk_unprepare(d.mclk);
		clk_put(d.mclk);
	}
	return ret;
}

static void __exit dei321_exit(void)
{
	if (proc_root)
		proc_remove(proc_root);
	platform_driver_unregister(&dei321_driver);
	if (!IS_ERR(d.aclk)) {
		clk_unprepare(d.aclk);
		clk_put(d.aclk);
	}
	if (!IS_ERR(d.mclk)) {
		clk_unprepare(d.mclk);
		clk_put(d.mclk);
	}
}

module_init(dei321_init);
module_exit(dei321_exit);
MODULE_DESCRIPTION("NA51068 DEI321 deinterlacer (open dei321_drv)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(DEI321_VERSION);
