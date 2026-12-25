// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_dei: driver for the NA51103 DEI engine (dei@f0610000,
 * "nvt,dei"): motion-adaptive deinterlacing with temporal noise reduction
 * of capture fields. Jobs come from open_kflow_dei as heads of one or more
 * job configurations (dei_drv_ctl_put_job); each configuration becomes one
 * block of a link list of register writes, the blocks of the heads that
 * fit are chained, and the list is fired with CTRL bit 31. The engine
 * reports the list done in the status register (bit 2) and interrupts;
 * the IRQ thread completes the heads and fires the next list. A list that
 * does not finish within DEI_TIMEOUT_MS fails its heads.
 *
 * Registers and the list format: docs/dei.md.
 */
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include "dei_eng_logic.h"
#include <nvt_compat.h>

#define DEI_VERSION		"1.00.01"
#define DEI_MAX_ENG		2	/* "nvt,dei", "nvt,dei2" */
#define DEI_LL_BLKS		DEI_DRV_MAX_JOBS_PER_HEAD	/* blocks per engine, one job each */
#define DEI_TIMEOUT_MS		1000

static short sw_bal_mode;
module_param(sw_bal_mode, short, 0644);
MODULE_PARM_DESC(sw_bal_mode, "sw_bal_mode");
static short max_job_queue_num = 20;
module_param(max_job_queue_num, short, 0444);
MODULE_PARM_DESC(max_job_queue_num, "max job queue num");
static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");
static int dei_debug;
module_param(dei_debug, int, 0644);
MODULE_PARM_DESC(dei_debug, "1: log every fired list");

#define dei_err(fmt, ...)	pr_err("kdrv_dei: %s: " fmt, __func__, ##__VA_ARGS__)
#define dei_dbg(fmt, ...)	do { \
	if (dei_debug) \
		pr_info("kdrv_dei: " fmt, ##__VA_ARGS__); \
} while (0)

struct dei_eng {
	struct device *dev;
	unsigned int id;
	void __iomem *base;
	int irq;
	struct clk *clk;

	spinlock_t lock;		/* everything below, registers */
	struct list_head queue;		/* heads waiting */
	struct list_head running;	/* heads of the fired list */
	unsigned int queued;
	unsigned int bscore;		/* load of queued and running heads */
	bool busy;
	bool done_pending;		/* set by the hard IRQ */
	u32 last_sts;
	struct timer_list wd;
	struct dei_regs shadow;

	u64 *ll_va;			/* DEI_LL_BLKS blocks of DEI_LL_BLK_CMDS */
	dma_addr_t ll_pa;

	unsigned long cnt_put, cnt_fire, cnt_done, cnt_err, cnt_timeout, cnt_irq;
	unsigned long cnt_bal;
};

static struct dei_eng *engines[DEI_MAX_ENG];
static DEFINE_SPINLOCK(engines_lock);
static struct proc_dir_entry *proc_root;

int dei_drv_eng_get_chip_num(void)
{
	return 1;
}
EXPORT_SYMBOL(dei_drv_eng_get_chip_num);

int dei_drv_eng_get_eng_num(void)
{
	int i, n = 0;

	for (i = 0; i < DEI_MAX_ENG; i++)
		if (READ_ONCE(engines[i]))
			n = i + 1;
	return n;
}
EXPORT_SYMBOL(dei_drv_eng_get_eng_num);

static u32 dei_rd(struct dei_eng *e, u32 off)
{
	return readl(e->base + off);
}

static void dei_wr(struct dei_eng *e, u32 off, u32 val)
{
	writel(val, e->base + off);
}

/* final status of a head; its jobs all have theirs */
static void dei_head_finish(struct dei_drv_job_head *h)
{
	struct dei_drv_job *j;
	int sts = DEI_DRV_STS_DONE;

	list_for_each_entry(j, &h->job_list, list)
		if (j->status != DEI_DRV_STS_DONE)
			sts = DEI_DRV_STS_ERROR;
	h->status = sts;
	h->ts_done = jiffies;
}

static void dei_run_callbacks(struct list_head *done)
{
	struct dei_drv_job_head *h, *t;

	list_for_each_entry_safe(h, t, done, node) {
		list_del_init(&h->node);
		if (h->callback)
			h->callback(h);
	}
}

/*
 * Build a link list from the queued heads that fit and fire it. Jobs whose
 * parameters are refused fail at once; heads with no job left to run go to
 * done. Lock held.
 */
static void dei_start(struct dei_eng *e, struct list_head *done)
{
	struct dei_drv_job_head *h, *t;
	struct dei_drv_job *j;
	u64 *blk = NULL;
	int nblk = 0, n = 0, m, ret;

	if (e->busy)
		return;
	list_for_each_entry_safe(h, t, &e->queue, node) {
		if (nblk + h->job_num > DEI_LL_BLKS)
			break;
		list_del(&h->node);
		e->queued--;
		h->ts_fire = jiffies;
		list_for_each_entry(j, &h->job_list, list) {
			ret = dei_prog_job(&e->shadow, &j->cfg);
			if (ret) {
				dei_err("eng %u: job refused (%d)\n", e->id, ret);
				j->status = DEI_DRV_STS_ERROR;
				continue;
			}
			m = dei_ll_emit(&e->shadow, e->ll_va + nblk * DEI_LL_BLK_CMDS,
					DEI_LL_BLK_CMDS);
			if (m < 0) {
				j->status = DEI_DRV_STS_ERROR;
				continue;
			}
			if (blk)	/* link the previous block to this one */
				blk[n] = dei_ll_next(e->ll_pa + (u64)nblk * DEI_LL_BLK_SIZE, 0);
			blk = e->ll_va + nblk * DEI_LL_BLK_CMDS;
			n = m;
			nblk++;
			j->status = DEI_DRV_STS_PEND;
		}
		list_add_tail(&h->node, &e->running);
	}
	if (!nblk) {
		/* nothing to run: every head taken has failed */
		list_for_each_entry_safe(h, t, &e->running, node) {
			e->bscore -= min(e->bscore, h->bscore);
			dei_head_finish(h);
			list_move_tail(&h->node, done);
		}
		return;
	}
	blk[n] = dei_ll_end(0);
	wmb();	/* the list is in coherent memory; order it before the fire */
	dei_wr(e, DEI_LL_ADDR, lower_32_bits(e->ll_pa));
	dei_wr(e, DEI_LL_ADDR_HI, upper_32_bits(e->ll_pa) & 0xf);
	dei_wr(e, DEI_CTRL, dei_ctrl_fire(dei_rd(e, DEI_CTRL), 1));
	e->busy = true;
	e->cnt_fire++;
	mod_timer(&e->wd, jiffies + msecs_to_jiffies(DEI_TIMEOUT_MS));
	dei_dbg("eng %u: fired %d block(s) at %pad\n", e->id, nblk, &e->ll_pa);
}

/* the running list ended (ok) or timed out; lock held */
static void dei_list_end(struct dei_eng *e, bool ok, struct list_head *done)
{
	struct dei_drv_job_head *h, *t;
	struct dei_drv_job *j;

	list_for_each_entry_safe(h, t, &e->running, node) {
		list_for_each_entry(j, &h->job_list, list)
			if (j->status == DEI_DRV_STS_PEND)
				j->status = ok ? DEI_DRV_STS_DONE : DEI_DRV_STS_ERROR;
		e->bscore -= min(e->bscore, h->bscore);
		dei_head_finish(h);
		if (h->status == DEI_DRV_STS_DONE)
			e->cnt_done++;
		else
			e->cnt_err++;
		list_move_tail(&h->node, done);
	}
	e->busy = false;
	dei_start(e, done);
}

static irqreturn_t dei_isr(int irq, void *data)
{
	struct dei_eng *e = data;
	u32 sts;

	spin_lock(&e->lock);
	sts = dei_rd(e, DEI_STATUS);
	if (!sts) {
		spin_unlock(&e->lock);
		return IRQ_NONE;
	}
	dei_wr(e, DEI_STATUS, sts);
	e->last_sts = sts;
	e->cnt_irq++;
	if (sts & (DEI_STS_ERR1 | DEI_STS_ERR3))
		dei_err("eng %u: status 0x%08x\n", e->id, sts);
	if (sts & DEI_STS_LL_DONE)
		e->done_pending = true;
	spin_unlock(&e->lock);
	return e->done_pending ? IRQ_WAKE_THREAD : IRQ_HANDLED;
}

static irqreturn_t dei_thread(int irq, void *data)
{
	struct dei_eng *e = data;
	unsigned long flags;
	LIST_HEAD(done);

	spin_lock_irqsave(&e->lock, flags);
	if (e->done_pending) {
		e->done_pending = false;
		if (e->busy) {
			del_timer(&e->wd);
			dei_list_end(e, true, &done);
		} else {
			dei_err("eng %u: list done while idle\n", e->id);
		}
	}
	spin_unlock_irqrestore(&e->lock, flags);
	dei_run_callbacks(&done);
	return IRQ_HANDLED;
}

static void dei_timeout(struct timer_list *t)
{
	struct dei_eng *e = from_timer(e, t, wd);
	unsigned long flags;
	LIST_HEAD(done);

	spin_lock_irqsave(&e->lock, flags);
	if (e->busy && !e->done_pending) {
		dei_err("eng %u: link list timeout (ctrl 0x%08x status 0x%08x)\n", e->id,
			dei_rd(e, DEI_CTRL), dei_rd(e, DEI_STATUS));
		e->cnt_timeout++;
		dei_wr(e, DEI_CTRL, dei_rd(e, DEI_CTRL) & ~(DEI_CTRL_LL_FIRE | DEI_CTRL_FIRE));
		dei_list_end(e, false, &done);
	}
	spin_unlock_irqrestore(&e->lock, flags);
	dei_run_callbacks(&done);
}

/* refuse a head: every job fails, the callback runs */
static int dei_put_job_err(struct dei_drv_job_head *h)
{
	struct dei_drv_job *j;

	list_for_each_entry(j, &h->job_list, list)
		j->status = DEI_DRV_STS_ERROR;
	h->status = DEI_DRV_STS_ERROR;
	if (h->callback)
		h->callback(h);
	return DEI_DRV_STS_ERROR;
}

/* sw_bal_mode=1: the probed engine with the least queued work */
static struct dei_eng *dei_pick_engine(unsigned int want)
{
	struct dei_eng *best = NULL, *e;
	unsigned int i;

	if (sw_bal_mode != 1)
		return want < DEI_MAX_ENG ? READ_ONCE(engines[want]) : NULL;
	for (i = 0; i < DEI_MAX_ENG; i++) {
		e = READ_ONCE(engines[i]);
		if (e && (!best || READ_ONCE(e->bscore) < READ_ONCE(best->bscore)))
			best = e;
	}
	return best;
}

int dei_drv_ctl_put_job(struct dei_drv_job_head *head)
{
	struct dei_drv_job *j;
	struct dei_eng *e;
	unsigned long flags;
	unsigned int n = 0, score = 0;
	LIST_HEAD(done);

	if (!head) {
		dei_err("no head\n");
		return DEI_DRV_STS_ERROR;
	}
	list_for_each_entry(j, &head->job_list, list) {
		n++;
		score += dei_job_bscore(&j->cfg);
	}
	if (!n || n != head->job_num || n > DEI_DRV_MAX_JOBS_PER_HEAD) {
		dei_err("job count %u (head says %u)\n", n, head->job_num);
		return dei_put_job_err(head);
	}
	if (!mod_init || head->chip != 0) {
		dei_err("chip %u not available\n", head->chip);
		return dei_put_job_err(head);
	}
	spin_lock_irqsave(&engines_lock, flags);
	e = dei_pick_engine(head->eng);
	if (e && sw_bal_mode == 1) {
		if (head->eng != e->id)
			e->cnt_bal++;
		head->eng = e->id;
	}
	spin_unlock_irqrestore(&engines_lock, flags);
	if (!e) {
		dei_err("engine %u not probed\n", head->eng);
		return dei_put_job_err(head);
	}

	spin_lock_irqsave(&e->lock, flags);
	if (e->queued >= (unsigned int)max(max_job_queue_num, (short)1)) {
		spin_unlock_irqrestore(&e->lock, flags);
		dei_err("eng %u: queue full (%u)\n", e->id, e->queued);
		return dei_put_job_err(head);
	}
	list_for_each_entry(j, &head->job_list, list)
		j->status = DEI_DRV_STS_QUEUE;
	head->status = DEI_DRV_STS_QUEUE;
	head->bscore = score;		/* sum of (w*h >> 10) */
	head->ts_put = jiffies;
	e->bscore += head->bscore;
	list_add_tail(&head->node, &e->queue);
	e->queued++;
	e->cnt_put++;
	dei_start(e, &done);
	spin_unlock_irqrestore(&e->lock, flags);
	dei_run_callbacks(&done);
	return DEI_DRV_STS_OK;
}
EXPORT_SYMBOL(dei_drv_ctl_put_job);

/* ---- /dev/kdrv_dei: the vendor's ioctl accepts everything and does nothing ---- */

static long dei_misc_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	return 0;
}

static const struct file_operations dei_misc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = dei_misc_ioctl,
	NVT_COMPAT_PTR_IOCTL	/* no commands: AArch32 callers alike */
};

static struct miscdevice dei_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kdrv_dei",
	.fops = &dei_misc_fops,
};

/* ---- /proc/kdrv_dei/{info,cmd,help,version} ---- */

static int dei_info_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	int i;

	seq_printf(m, "kdrv_dei %s sw_bal_mode %d max_job_queue_num %d init %d\n",
		   DEI_VERSION, sw_bal_mode, max_job_queue_num, mod_init);
	seq_puts(m, "eng irq busy queued bscore     put    fire    done     err timeout     irq status\n");
	for (i = 0; i < DEI_MAX_ENG; i++) {
		struct dei_eng *e = READ_ONCE(engines[i]);

		if (!e)
			continue;
		spin_lock_irqsave(&e->lock, flags);
		seq_printf(m, "%3u %3d %4d %6u %6u %7lu %7lu %7lu %7lu %7lu %7lu 0x%08x\n",
			   e->id, e->irq, e->busy, e->queued, e->bscore, e->cnt_put,
			   e->cnt_fire, e->cnt_done, e->cnt_err, e->cnt_timeout, e->cnt_irq,
			   e->last_sts);
		spin_unlock_irqrestore(&e->lock, flags);
	}
	return 0;
}

static int dei_help_show(struct seq_file *m, void *v)
{
	seq_puts(m, "echo r <eng> <offset> > cmd          read a register (kernel log)\n");
	seq_puts(m, "echo w <eng> <offset> <value> > cmd  write a register\n");
	seq_puts(m, "cat info                             engines, queues and counters\n");
	return 0;
}

static int dei_version_show(struct seq_file *m, void *v)
{
	seq_printf(m, "kdrv_dei %s (open)\n", DEI_VERSION);
	return 0;
}

static int dei_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, PDE_DATA(inode), NULL);
}

static ssize_t dei_cmd_write(struct file *file, const char __user *ubuf, size_t count,
			     loff_t *ppos)
{
	char buf[64], *p = buf, *argv[4] = { NULL };
	unsigned long eng, off, val, flags;
	struct dei_eng *e;
	int argc = 0;

	if (count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = '\0';
	while (argc < ARRAY_SIZE(argv)) {
		char *t = strsep(&p, " \t\n");

		if (!t)
			break;
		if (*t)
			argv[argc++] = t;
	}
	if (argc < 3 || kstrtoul(argv[1], 0, &eng) || eng >= DEI_MAX_ENG ||
	    kstrtoul(argv[2], 0, &off) || off >= 0x1000 || (off & 3))
		return -EINVAL;
	e = READ_ONCE(engines[eng]);
	if (!e)
		return -ENODEV;
	if (argc == 3 && !strcmp(argv[0], "r")) {
		pr_info("kdrv_dei%lu: [0x%03lx] = 0x%08x\n", eng, off, dei_rd(e, off));
		return count;
	}
	if (argc == 4 && !strcmp(argv[0], "w") && !kstrtoul(argv[3], 0, &val)) {
		spin_lock_irqsave(&e->lock, flags);
		dei_wr(e, off, val);
		spin_unlock_irqrestore(&e->lock, flags);
		return count;
	}
	return -EINVAL;
}

static int dei_cmd_show(struct seq_file *m, void *v)
{
	return 0;
}

static int dei_cmd_open(struct inode *inode, struct file *file)
{
	return single_open(file, dei_cmd_show, NULL);
}

static const struct proc_ops dei_ro_ops = {
	.proc_open = dei_info_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops dei_cmd_ops = {
	.proc_open = dei_cmd_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = dei_cmd_write,
	.proc_release = single_release,
};

static int dei_proc_init(void)
{
	proc_root = proc_mkdir("kdrv_dei", NULL);
	if (!proc_root)
		return -ENOMEM;
	if (!proc_create_data("info", 0444, proc_root, &dei_ro_ops, dei_info_show) ||
	    !proc_create_data("help", 0444, proc_root, &dei_ro_ops, dei_help_show) ||
	    !proc_create_data("version", 0444, proc_root, &dei_ro_ops, dei_version_show) ||
	    !proc_create("cmd", 0644, proc_root, &dei_cmd_ops)) {
		proc_remove(proc_root);
		return -ENOMEM;
	}
	return 0;
}

/* ---- platform device ---- */

static const struct of_device_id dei_of_match[] = {
	{ .compatible = "nvt,dei", .data = (void *)0 },
	{ .compatible = "nvt,dei2", .data = (void *)1 },
	{ }
};
MODULE_DEVICE_TABLE(of, dei_of_match);

static int dei_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct of_device_id *match = of_match_device(dei_of_match, dev);
	struct dei_eng *e;
	unsigned long flags;
	int ret;

	if (!match)
		return -ENODEV;
	e = devm_kzalloc(dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = dev;
	e->id = (unsigned long)match->data;
	spin_lock_init(&e->lock);
	INIT_LIST_HEAD(&e->queue);
	INIT_LIST_HEAD(&e->running);
	timer_setup(&e->wd, dei_timeout, 0);

	e->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(e->base))
		return PTR_ERR(e->base);
	e->irq = platform_get_irq(pdev, 0);
	if (e->irq < 0)
		return e->irq;

	/* the vendor asks for the clock named after the device ("f0610000.dei") */
	e->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(e->clk))
		e->clk = devm_clk_get(dev, dev_name(dev));
	if (IS_ERR(e->clk)) {
		dev_warn(dev, "no clock, assuming it is on\n");
		e->clk = NULL;
	} else {
		ret = clk_prepare_enable(e->clk);
		if (ret)
			return ret;
	}

	ret = dma_set_coherent_mask(dev, DMA_BIT_MASK(32));
	if (ret)
		dev_warn(dev, "no 32-bit DMA mask (%d)\n", ret);
	e->ll_va = dma_alloc_coherent(dev, DEI_LL_BLKS * DEI_LL_BLK_SIZE, &e->ll_pa, GFP_KERNEL);
	if (!e->ll_va) {
		ret = -ENOMEM;
		goto err_clk;
	}

	dei_wr(e, DEI_STATUS, dei_rd(e, DEI_STATUS));	/* stale status from the boot loader */
	ret = devm_request_threaded_irq(dev, e->irq, dei_isr, dei_thread, 0,
					e->id ? "dei2" : "dei", e);
	if (ret)
		goto err_dma;

	spin_lock_irqsave(&engines_lock, flags);
	if (engines[e->id]) {
		spin_unlock_irqrestore(&engines_lock, flags);
		ret = -EBUSY;
		goto err_irq;
	}
	WRITE_ONCE(engines[e->id], e);
	spin_unlock_irqrestore(&engines_lock, flags);
	platform_set_drvdata(pdev, e);
	dev_info(dev, "DEI engine %u, irq %d\n", e->id, e->irq);
	return 0;

err_irq:
	devm_free_irq(dev, e->irq, e);
err_dma:
	dma_free_coherent(dev, DEI_LL_BLKS * DEI_LL_BLK_SIZE, e->ll_va, e->ll_pa);
err_clk:
	if (e->clk)
		clk_disable_unprepare(e->clk);
	return ret;
}

static int dei_remove(struct platform_device *pdev)
{
	struct dei_eng *e = platform_get_drvdata(pdev);
	struct dei_drv_job_head *h, *t;
	unsigned long flags;
	LIST_HEAD(done);

	spin_lock_irqsave(&engines_lock, flags);
	WRITE_ONCE(engines[e->id], NULL);
	spin_unlock_irqrestore(&engines_lock, flags);

	/* kflow_dei is gone (it depends on us); fail anything left anyway */
	spin_lock_irqsave(&e->lock, flags);
	list_splice_tail_init(&e->queue, &e->running);
	e->queued = 0;
	list_for_each_entry_safe(h, t, &e->running, node) {
		struct dei_drv_job *j;

		list_for_each_entry(j, &h->job_list, list)
			if (j->status != DEI_DRV_STS_ERROR)
				j->status = DEI_DRV_STS_FLUSH;
		dei_head_finish(h);
		list_move_tail(&h->node, &done);
	}
	e->busy = false;
	spin_unlock_irqrestore(&e->lock, flags);
	devm_free_irq(&pdev->dev, e->irq, e);
	del_timer_sync(&e->wd);
	dei_run_callbacks(&done);
	dma_free_coherent(&pdev->dev, DEI_LL_BLKS * DEI_LL_BLK_SIZE, e->ll_va, e->ll_pa);
	if (e->clk)
		clk_disable_unprepare(e->clk);
	return 0;
}

static struct platform_driver dei_driver = {
	.probe = dei_probe,
	.remove = dei_remove,
	.driver = {
		.name = "kdrv_dei",
		.of_match_table = dei_of_match,
	},
};

static int __init dei_init(void)
{
	int ret;

	pr_info("kdrv_dei %s (open) sw_bal_mode %d\n", DEI_VERSION, sw_bal_mode);
	ret = platform_driver_register(&dei_driver);
	if (ret)
		return ret;
	ret = misc_register(&dei_misc);
	if (ret)
		goto err_drv;
	ret = dei_proc_init();
	if (ret)
		goto err_misc;
	return 0;

err_misc:
	misc_deregister(&dei_misc);
err_drv:
	platform_driver_unregister(&dei_driver);
	return ret;
}

static void __exit dei_exit(void)
{
	proc_remove(proc_root);
	misc_deregister(&dei_misc);
	platform_driver_unregister(&dei_driver);
}

module_init(dei_init);
module_exit(dei_exit);

MODULE_DESCRIPTION("NA51103 DEI engine (open kdrv_dei)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(DEI_VERSION);
