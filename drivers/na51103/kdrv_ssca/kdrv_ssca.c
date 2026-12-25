// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_ssca: driver for the NA51103 SSCA 2D scaler (ssca@f0310000,
 * "nvt,ssca"), the engine behind hd_gfx_scale(). Its one user is
 * open_kflow_gfx, through ssca_drv_ctl_put_job().
 *
 * A job is a head with job_num configurations (include/kdrv_gfx2d/).
 * Jobs are queued (max_job_queue_num) and run one configuration at a time
 * by a worker: the configuration's link list (one register set per input
 * stripe) is written to a coherent buffer and fired; the list-end
 * interrupt completes it, or a 1 s timeout stops and resets the engine.
 * When all of a job's configurations have a status the job's callback
 * runs, from the worker. Registers: docs/gfx2d.md.
 */
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <nvt_compat.h>
#include <nvt_abi.h>
#include "ssca_logic.h"

#define SSCA_VERSION		"1.00.01"

static short max_job_queue_num = 20;
module_param(max_job_queue_num, short, 0444);
MODULE_PARM_DESC(max_job_queue_num, "max job queue num");
static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");

#define SSCA_JOB_TIMEOUT	msecs_to_jiffies(1000)
#define SSCA_LL_BYTES		PAGE_SIZE

struct ssca_eng {
	struct device *dev;
	void __iomem *base;
	int irq;
	struct clk *clk;
	bool clk_on;
	bool gating;			/* clock off while idle */

	void *ll_va;			/* one configuration's list */
	dma_addr_t ll_pa;
	int ll_cmds;			/* of the last list, for ll_list */

	spinlock_t lock;		/* queue, counters, sts */
	struct gfx2d_job_head **q;	/* ring of max_job_queue_num jobs */
	unsigned int q_len, q_head, q_count;
	bool dead;			/* being removed: no new jobs */
	struct work_struct work;
	struct workqueue_struct *wq;
	struct completion done;
	u32 sts;

	struct mutex run_lock;		/* the worker vs. proc register access */
	u64 busy_ns, busy_mark_ns, util_mark_ns;
	unsigned int put_cnt, cb_cnt, cfg_done, cfg_err, timeouts;
	unsigned int util_jobs;

	struct proc_dir_entry *proc;
};

static struct ssca_eng *ssca;

#define ssca_err(fmt, ...) pr_err("kdrv_ssca: %s: " fmt, __func__, ##__VA_ARGS__)

static u32 ssca_rd(struct ssca_eng *e, u32 off)
{
	return readl(e->base + off);
}

static void ssca_wr(struct ssca_eng *e, u32 off, u32 val)
{
	writel(val, e->base + off);
}

int ssca_drv_eng_get_chip_num(void)
{
	return 1;
}
EXPORT_SYMBOL(ssca_drv_eng_get_chip_num);

int ssca_drv_eng_get_eng_num(void)
{
	return 1;
}
EXPORT_SYMBOL(ssca_drv_eng_get_eng_num);

static void ssca_clk(struct ssca_eng *e, bool on)
{
	if (!e->clk || e->clk_on == on)
		return;
	if (on) {
		if (clk_enable(e->clk))
			return;
	} else {
		clk_disable(e->clk);
	}
	e->clk_on = on;
}

/* the vendor's open sequence: interrupts off, status cleared, soft reset */
static void ssca_hw_reset(struct ssca_eng *e)
{
	u32 ctrl;

	ssca_wr(e, SSCA_INTEN, 0);
	ssca_wr(e, SSCA_INTSTS, SSCA_INT_LL_END | SSCA_INT_FRM_END | 1);
	ctrl = ssca_rd(e, SSCA_CTRL);
	ssca_wr(e, SSCA_CTRL, ctrl | SSCA_CTRL_RESET);
	ssca_wr(e, SSCA_CTRL, ctrl & ~SSCA_CTRL_RESET);
}

static irqreturn_t ssca_isr(int irq, void *data)
{
	struct ssca_eng *e = data;
	u32 sts = ssca_rd(e, SSCA_INTSTS);

	if (!sts)
		return IRQ_NONE;
	ssca_wr(e, SSCA_INTSTS, sts);
	spin_lock(&e->lock);
	e->sts |= sts;
	spin_unlock(&e->lock);
	complete(&e->done);
	return IRQ_HANDLED;
}

/* run one configuration's list; its status */
static int ssca_run_cfg(struct ssca_eng *e, struct ssca_job_cfg *c)
{
	unsigned long flags;
	u32 sts, ctrl;
	int n;

	n = ssca_build_ll(c, (u32)e->ll_pa, e->ll_va, SSCA_LL_BYTES / 8);
	if (n < 0)
		return GFX2D_STS_ERR;
	e->ll_cmds = n;
	/* the coherent buffer's writes before the engine reads it */
	wmb();
	spin_lock_irqsave(&e->lock, flags);
	e->sts = 0;
	spin_unlock_irqrestore(&e->lock, flags);
	reinit_completion(&e->done);
	ssca_wr(e, SSCA_LL_ADDR_HI, 0);
	ssca_wr(e, SSCA_LL_ADDR, (u32)e->ll_pa);
	ctrl = ssca_rd(e, SSCA_CTRL) & ~(SSCA_CTRL_START | SSCA_CTRL_LL_FIRE | SSCA_CTRL_RESET);
	ssca_wr(e, SSCA_CTRL, ctrl | SSCA_CTRL_LL_FIRE);
	if (!wait_for_completion_timeout(&e->done, SSCA_JOB_TIMEOUT)) {
		ssca_err("timeout (ctrl 0x%08x sts 0x%08x)\n", ssca_rd(e, SSCA_CTRL),
			 ssca_rd(e, SSCA_INTSTS));
		ssca_wr(e, SSCA_CTRL, ssca_rd(e, SSCA_CTRL) | SSCA_CTRL_LL_STOP);
		ssca_hw_reset(e);
		e->timeouts++;
		return GFX2D_STS_ERR;
	}
	spin_lock_irqsave(&e->lock, flags);
	sts = e->sts;
	spin_unlock_irqrestore(&e->lock, flags);
	return (sts & (SSCA_INT_LL_END | SSCA_INT_FRM_END)) ? GFX2D_STS_DONE : GFX2D_STS_ERR;
}

static void ssca_finish(struct ssca_eng *e, struct gfx2d_job_head *head)
{
	e->cb_cnt++;
	head->callback(head);
}

static void ssca_work(struct work_struct *work)
{
	struct ssca_eng *e = container_of(work, struct ssca_eng, work);
	struct gfx2d_job_head *head;
	struct ssca_job_cfg *c;
	unsigned long flags;
	u64 t0;

	for (;;) {
		spin_lock_irqsave(&e->lock, flags);
		if (!e->q_count) {
			spin_unlock_irqrestore(&e->lock, flags);
			break;
		}
		head = e->q[e->q_head];
		e->q_head = (e->q_head + 1) % e->q_len;
		e->q_count--;
		spin_unlock_irqrestore(&e->lock, flags);

		mutex_lock(&e->run_lock);
		ssca_clk(e, true);
		t0 = ktime_get_ns();
		list_for_each_entry(c, &head->cfg_list, list) {
			c->status = GFX2D_STS_PROC;
			c->status = ssca_run_cfg(e, c);
			if (c->status == GFX2D_STS_DONE)
				e->cfg_done++;
			else
				e->cfg_err++;
		}
		e->busy_ns += ktime_get_ns() - t0;
		e->util_jobs++;
		if (e->gating)
			ssca_clk(e, false);
		mutex_unlock(&e->run_lock);
		ssca_finish(e, head);
	}
}

/* vendor ssca_drv_ctl_put_job_err: every configuration ERR, then the callback */
static void ssca_put_job_err(struct gfx2d_job_head *head)
{
	struct ssca_job_cfg *c;

	list_for_each_entry(c, &head->cfg_list, list)
		c->status = GFX2D_STS_ERR;
	head->callback(head);
}

int ssca_drv_ctl_put_job(struct gfx2d_job_head *head)
{
	struct ssca_eng *e = READ_ONCE(ssca);
	struct ssca_job_cfg *c;
	unsigned long flags;
	unsigned int n = 0;

	if (!head || !head->callback) {
		ssca_err("job head error\n");
		return GFX2D_PUT_JOB_ERR;
	}
	list_for_each_entry(c, &head->cfg_list, list) {
		c->status = GFX2D_STS_QUEUE;
		n++;
	}
	if (n != head->job_num || !n) {
		ssca_err("error job cnt mismatch(%u %u)\n", n, head->job_num);
		goto err;
	}
	if (!e || !mod_init || head->chip || head->eng) {
		ssca_err("job(%u %u): no engine\n", head->chip, head->eng);
		goto err;
	}
	spin_lock_irqsave(&e->lock, flags);
	if (e->dead || e->q_count == e->q_len) {
		spin_unlock_irqrestore(&e->lock, flags);
		ssca_err("queue full (%u) or engine going\n", e->q_len);
		goto err;
	}
	e->q[(e->q_head + e->q_count) % e->q_len] = head;
	e->q_count++;
	e->put_cnt++;
	spin_unlock_irqrestore(&e->lock, flags);
	queue_work(e->wq, &e->work);
	return GFX2D_PUT_JOB_OK;
err:
	ssca_put_job_err(head);
	return GFX2D_PUT_JOB_ERR;
}
EXPORT_SYMBOL(ssca_drv_ctl_put_job);

/* ---- /proc/kdrv_ssca ---- */

static int ssca_cmd_show(struct seq_file *m, void *v)
{
	seq_puts(m, "read cmd: echo [cmd] > cmd\n");
	seq_puts(m, "  ver        driver version\n");
	seq_puts(m, "  dump_info  engine state and counters (kernel log)\n");
	seq_puts(m, "  ll_list    the last link list (kernel log)\n");
	seq_puts(m, "  r <off>    read a register (kernel log)\n");
	seq_puts(m, "write cmd: echo w <off> <val> > cmd\n");
	return 0;
}

static int ssca_cmd_open(struct inode *inode, struct file *file)
{
	return single_open(file, ssca_cmd_show, NULL);
}

static void ssca_dump_info(struct ssca_eng *e)
{
	pr_info("kdrv_ssca: chip 0 eng 0 irq %d clk %s gating %d queue %u/%u\n", e->irq,
		e->clk_on ? "on" : "off", e->gating, e->q_count, e->q_len);
	pr_info("kdrv_ssca: put %u callback %u cfg done %u err %u timeouts %u\n",
		e->put_cnt, e->cb_cnt, e->cfg_done, e->cfg_err, e->timeouts);
	pr_info("kdrv_ssca: ctrl 0x%08x inten 0x%08x sts 0x%08x ll 0x%08x\n",
		ssca_rd(e, SSCA_CTRL), ssca_rd(e, SSCA_INTEN), ssca_rd(e, SSCA_INTSTS),
		ssca_rd(e, SSCA_LL_ADDR));
}

static ssize_t ssca_cmd_write(struct file *file, const char __user *ubuf, size_t count,
			      loff_t *ppos)
{
	struct ssca_eng *e = PDE_DATA(file_inode(file));
	char buf[64], *p = buf, *argv[3] = { NULL };
	unsigned long off, val;
	const u32 *ll;
	int argc = 0, i;

	if (!count || count >= sizeof(buf))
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
	if (!argc)
		return -EINVAL;
	mutex_lock(&e->run_lock);
	ssca_clk(e, true);
	if (!strcmp(argv[0], "ver")) {
		pr_info("kdrv_ssca Version: %s (open)\n", SSCA_VERSION);
	} else if (!strcmp(argv[0], "dump_info")) {
		ssca_dump_info(e);
	} else if (!strcmp(argv[0], "ll_list")) {
		ll = e->ll_va;
		for (i = 0; i < e->ll_cmds; i++)
			pr_info("kdrv_ssca: ll[%d] %08x_%08x\n", i, ll[2 * i + 1], ll[2 * i]);
	} else if (argc == 2 && !strcmp(argv[0], "r") && !kstrtoul(argv[1], 0, &off) &&
		   off < SSCA_REG_SIZE && !(off & 3)) {
		pr_info("kdrv_ssca: [0x%03lx] = 0x%08x\n", off, ssca_rd(e, off));
	} else if (argc == 3 && !strcmp(argv[0], "w") && !kstrtoul(argv[1], 0, &off) &&
		   off < SSCA_REG_SIZE && !(off & 3) && !kstrtoul(argv[2], 0, &val)) {
		ssca_wr(e, off, val);
	} else {
		count = -EINVAL;
	}
	if (e->gating && !e->q_count)
		ssca_clk(e, false);
	mutex_unlock(&e->run_lock);
	return count;
}

static const struct proc_ops ssca_cmd_ops = {
	.proc_open = ssca_cmd_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = ssca_cmd_write,
	.proc_release = single_release,
};

static int ssca_util_show(struct seq_file *m, void *v)
{
	struct ssca_eng *e = m->private;
	u64 now = ktime_get_ns(), span = now - e->util_mark_ns, busy = e->busy_ns - e->busy_mark_ns;
	unsigned int usage = span ? (unsigned int)div64_u64(busy * 100, span) : 0;
	unsigned int fps = span ? (unsigned int)div64_u64((u64)e->util_jobs * NSEC_PER_SEC, span) : 0;

	seq_puts(m, "chip eng usage    fps\n");
	seq_printf(m, "%4d %3d %5u %6u\n", 0, 0, usage, fps);
	e->util_mark_ns = now;
	e->busy_mark_ns = e->busy_ns;
	e->util_jobs = 0;
	return 0;
}

static int ssca_util_open(struct inode *inode, struct file *file)
{
	return single_open(file, ssca_util_show, PDE_DATA(inode));
}

static const struct proc_ops ssca_util_ops = {
	.proc_open = ssca_util_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int ssca_gating_show(struct seq_file *m, void *v)
{
	struct ssca_eng *e = m->private;

	seq_printf(m, "gating en = %d\n", e->gating);
	seq_puts(m, "command: echo <1:enable, 0:disable>\n");
	return 0;
}

static int ssca_gating_open(struct inode *inode, struct file *file)
{
	return single_open(file, ssca_gating_show, PDE_DATA(inode));
}

static ssize_t ssca_gating_write(struct file *file, const char __user *ubuf, size_t count,
				 loff_t *ppos)
{
	struct ssca_eng *e = PDE_DATA(file_inode(file));
	int v;

	if (kstrtoint_from_user(ubuf, count, 0, &v) || (v != 0 && v != 1))
		return -EINVAL;
	mutex_lock(&e->run_lock);
	e->gating = v;
	ssca_clk(e, !v || e->q_count);
	mutex_unlock(&e->run_lock);
	return count;
}

static const struct proc_ops ssca_gating_ops = {
	.proc_open = ssca_gating_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = ssca_gating_write,
	.proc_release = single_release,
};

/* ---- misc device (the vendor registers one; its ioctl does nothing) ---- */

static long ssca_misc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return 0;
}

static const struct file_operations ssca_misc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = ssca_misc_ioctl,
	NVT_COMPAT_PTR_IOCTL	/* does nothing either way */
};

static struct miscdevice ssca_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kdrv_ssca",
	.fops = &ssca_misc_fops,
};

/* ---- platform driver ---- */

static int ssca_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct ssca_eng *e;
	int ret;

	if (ssca) {
		dev_err(dev, "only one SSCA\n");
		return -EBUSY;
	}
	e = devm_kzalloc(dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = dev;
	spin_lock_init(&e->lock);
	mutex_init(&e->run_lock);
	init_completion(&e->done);
	INIT_WORK(&e->work, ssca_work);
	e->q_len = max_job_queue_num > 0 ? max_job_queue_num : 1;
	e->q = devm_kcalloc(dev, e->q_len, sizeof(*e->q), GFP_KERNEL);
	if (!e->q)
		return -ENOMEM;

	e->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(e->base))
		return PTR_ERR(e->base);
	e->irq = platform_get_irq(pdev, 0);
	if (e->irq < 0)
		return e->irq;
	/* the vendor asks for the clock named after the device, "f0310000.ssca" */
	e->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(e->clk))
		e->clk = devm_clk_get(dev, dev_name(dev));
	if (IS_ERR(e->clk)) {
		dev_warn(dev, "no clock, assuming it is on\n");
		e->clk = NULL;
	} else {
		ret = clk_prepare(e->clk);
		if (ret)
			return ret;
	}
	ssca_clk(e, true);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		goto err_clk;
	e->ll_va = dma_alloc_coherent(dev, SSCA_LL_BYTES, &e->ll_pa, GFP_KERNEL);
	if (!e->ll_va) {
		ret = -ENOMEM;
		goto err_clk;
	}
	e->wq = alloc_ordered_workqueue("kdrv_ssca", WQ_HIGHPRI);
	if (!e->wq) {
		ret = -ENOMEM;
		goto err_ll;
	}
	ssca_hw_reset(e);
	ret = devm_request_irq(dev, e->irq, ssca_isr, 0, "ssca", e);
	if (ret)
		goto err_wq;

	e->proc = proc_mkdir("kdrv_ssca", NULL);
	if (!e->proc || !proc_create_data("cmd", 0644, e->proc, &ssca_cmd_ops, e) ||
	    !proc_create_data("utilization", 0444, e->proc, &ssca_util_ops, e) ||
	    !proc_create_data("gating_en", 0644, e->proc, &ssca_gating_ops, e)) {
		ret = -ENOMEM;
		goto err_proc;
	}
	e->util_mark_ns = ktime_get_ns();
	platform_set_drvdata(pdev, e);
	WRITE_ONCE(ssca, e);
	dev_info(dev, "SSCA, irq %d, %u jobs queued at most%s\n", e->irq, e->q_len,
		 mod_init ? "" : " (mod_init=0: not started)");
	return 0;

err_proc:
	proc_remove(e->proc);
	devm_free_irq(dev, e->irq, e);
err_wq:
	destroy_workqueue(e->wq);
err_ll:
	dma_free_coherent(dev, SSCA_LL_BYTES, e->ll_va, e->ll_pa);
err_clk:
	ssca_clk(e, false);
	if (e->clk)
		clk_unprepare(e->clk);
	return ret;
}

static int ssca_remove(struct platform_device *pdev)
{
	struct ssca_eng *e = platform_get_drvdata(pdev);
	unsigned long flags;

	spin_lock_irqsave(&e->lock, flags);
	e->dead = true;
	spin_unlock_irqrestore(&e->lock, flags);
	WRITE_ONCE(ssca, NULL);
	/* runs what is queued: every job still gets its callback */
	flush_workqueue(e->wq);
	destroy_workqueue(e->wq);
	proc_remove(e->proc);
	ssca_wr(e, SSCA_INTEN, 0);
	devm_free_irq(&pdev->dev, e->irq, e);
	dma_free_coherent(&pdev->dev, SSCA_LL_BYTES, e->ll_va, e->ll_pa);
	ssca_clk(e, false);
	if (e->clk)
		clk_unprepare(e->clk);
	return 0;
}

static const struct of_device_id ssca_of_match[] = {
	{ .compatible = "nvt,ssca" },
	{ }
};
MODULE_DEVICE_TABLE(of, ssca_of_match);

static struct platform_driver ssca_driver = {
	.probe = ssca_probe,
	.remove = ssca_remove,
	.driver = {
		.name = "kdrv_ssca",
		.of_match_table = ssca_of_match,
	},
};

static int __init ssca_init(void)
{
	int ret;

	/*
	 * The job structures are kflow_gfx's and ours only; they keep the
	 * vendor AArch32 layout (32-bit engine addresses: the user's
	 * pointer-wide struct gfx_ssca_img is converted by kflow_gfx). The
	 * configuration is pinned in AArch32 only (the vendor AArch64 one is
	 * 0x70 bytes); the head is the vendor's in both widths.
	 */
	BUILD_BUG_ON(sizeof(struct ssca_img) != 0x1c);
	BUILD_BUG_ON(offsetof(struct ssca_job_cfg, status) != 0x40);
#if !NVT_ABI_64
	BUILD_BUG_ON(sizeof(struct ssca_job_cfg) != 0x4c);
#endif
	BUILD_BUG_ON(sizeof(struct gfx2d_job_head) != NVT_ABI(0x28, 0x40));
	pr_info("kdrv_ssca Version: %s (open)\n", SSCA_VERSION);
	ret = platform_driver_register(&ssca_driver);
	if (ret)
		return ret;
	ret = misc_register(&ssca_misc);
	if (ret)
		platform_driver_unregister(&ssca_driver);
	return ret;
}

static void __exit ssca_exit(void)
{
	misc_deregister(&ssca_misc);
	platform_driver_unregister(&ssca_driver);
}

module_init(ssca_init);
module_exit(ssca_exit);

MODULE_DESCRIPTION("NA51103 SSCA 2D scaler (open kdrv_ssca)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(SSCA_VERSION);
