// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_age: driver for the NA51103 AGE 2D graphics engine
 * (age@f03a0000, "nvt,age"): copy, rotate, fill. Its one user is
 * open_kflow_gfx (hd_gfx_copy / draw_rect / draw_line / rotate), through
 * age_drv_ctl_put_job().
 *
 * A job is a head with job_num configurations (include/kdrv_gfx2d/).
 * Jobs are queued (max_job_queue_num) and run one configuration at a time
 * by a worker: the configuration's link list (register writes, start,
 * wait for idle, end) is written to a coherent buffer and fired; the
 * list-done interrupt completes it, or a 1 s timeout resets the engine.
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
#include "age_logic.h"

#define AGE_VERSION		"1.00.05"

static short max_job_queue_num = 20;
module_param(max_job_queue_num, short, 0444);
MODULE_PARM_DESC(max_job_queue_num, "max job queue num");
static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");

#define AGE_JOB_TIMEOUT	msecs_to_jiffies(1000)
#define AGE_LL_BYTES		PAGE_SIZE

struct age_eng {
	struct device *dev;
	void __iomem *base;
	int irq;
	struct clk *clk;
	bool clk_on;
	bool gating;			/* clock off while idle */

	void *ll_va;			/* one configuration's list */
	dma_addr_t ll_pa;
	int ll_cmds;			/* of the last list, for ll_list */
	struct age_img img;		/* the worker's scratch register image */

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
	unsigned int put_cnt, cb_cnt, cfg_done, cfg_err, timeouts, op_errs;
	unsigned int util_jobs;

	struct proc_dir_entry *proc;
};

static struct age_eng *age;

#define age_err(fmt, ...) pr_err("kdrv_age: %s: " fmt, __func__, ##__VA_ARGS__)

static u32 age_rd(struct age_eng *e, u32 off)
{
	return readl(e->base + off);
}

static void age_wr(struct age_eng *e, u32 off, u32 val)
{
	writel(val, e->base + off);
}

int age_drv_eng_get_chip_num(void)
{
	return 1;
}
EXPORT_SYMBOL(age_drv_eng_get_chip_num);

int age_drv_eng_get_eng_num(void)
{
	return 1;
}
EXPORT_SYMBOL(age_drv_eng_get_eng_num);

static void age_clk(struct age_eng *e, bool on)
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

/* the vendor's open sequence (age_eng_int_soft_reset_hw_reg) */
static void age_hw_reset(struct age_eng *e)
{
	if (age_rd(e, AGE_STS) == 0xffffffff)
		dev_warn(e->dev, "status reads 0xffffffff\n");
	age_wr(e, AGE_RESET, age_rd(e, AGE_RESET) | (1u << 31));
	age_wr(e, AGE_CTRL, age_rd(e, AGE_CTRL) | AGE_CTRL_RESET_BITS);
}

static irqreturn_t age_isr(int irq, void *data)
{
	struct age_eng *e = data;
	u32 sts;

	/*
	 * List mode only. As the vendor's handler reads 0x404: bit 0 the list
	 * still busy (nothing to do yet), bit 1 an op code error; with bit 0
	 * clear the list is over. Nothing is written back.
	 */
	if (!age_rd(e, AGE_LL_MODE))
		return IRQ_NONE;
	sts = age_rd(e, AGE_LL_STS);
	if (sts & AGE_LL_BUSY)
		return IRQ_HANDLED;
	spin_lock(&e->lock);
	e->sts |= sts;
	spin_unlock(&e->lock);
	complete(&e->done);
	return IRQ_HANDLED;
}

/* run one configuration's list; its status */
static int age_run_cfg(struct age_eng *e, struct age_job_cfg *c)
{
	unsigned long flags;
	u32 sts;
	int n;

	n = age_build_ll(c, &e->img, e->ll_va, AGE_LL_BYTES / 8);
	if (n < 0)
		return GFX2D_STS_ERR;
	e->ll_cmds = n;
	/* the coherent buffer's writes before the engine reads it */
	wmb();
	spin_lock_irqsave(&e->lock, flags);
	e->sts = 0;
	spin_unlock_irqrestore(&e->lock, flags);
	reinit_completion(&e->done);
	age_wr(e, AGE_LL_ADDR, (u32)e->ll_pa);
	age_wr(e, AGE_LL_ADDR_HI, 0);
	age_wr(e, AGE_LL_FIRE, AGE_LL_FIRE_PREP);
	age_wr(e, AGE_LL_FIRE, AGE_LL_FIRE_GO);
	if (!wait_for_completion_timeout(&e->done, AGE_JOB_TIMEOUT)) {
		age_err("timeout (ctrl 0x%08x sts 0x%08x)\n", age_rd(e, AGE_CTRL),
			 age_rd(e, AGE_STS));
		age_hw_reset(e);
		e->timeouts++;
		return GFX2D_STS_ERR;
	}
	spin_lock_irqsave(&e->lock, flags);
	sts = e->sts;
	spin_unlock_irqrestore(&e->lock, flags);
	/* the vendor completes the list's jobs with the error bit set too; so does this */
	if (sts & AGE_LL_OPERR) {
		e->op_errs++;
		dev_dbg(e->dev, "list status 0x%08x (op code error bit)\n", sts);
	}
	return GFX2D_STS_DONE;
}

static void age_finish(struct age_eng *e, struct gfx2d_job_head *head)
{
	e->cb_cnt++;
	head->callback(head);
}

static void age_work(struct work_struct *work)
{
	struct age_eng *e = container_of(work, struct age_eng, work);
	struct gfx2d_job_head *head;
	struct age_job_cfg *c;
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
		age_clk(e, true);
		t0 = ktime_get_ns();
		list_for_each_entry(c, &head->cfg_list, list) {
			c->status = GFX2D_STS_PROC;
			c->status = age_run_cfg(e, c);
			if (c->status == GFX2D_STS_DONE)
				e->cfg_done++;
			else
				e->cfg_err++;
		}
		e->busy_ns += ktime_get_ns() - t0;
		e->util_jobs++;
		if (e->gating)
			age_clk(e, false);
		mutex_unlock(&e->run_lock);
		age_finish(e, head);
	}
}

/* vendor age_drv_ctl_put_job_err: every configuration ERR, then the callback */
static void age_put_job_err(struct gfx2d_job_head *head)
{
	struct age_job_cfg *c;

	list_for_each_entry(c, &head->cfg_list, list)
		c->status = GFX2D_STS_ERR;
	head->callback(head);
}

int age_drv_ctl_put_job(struct gfx2d_job_head *head)
{
	struct age_eng *e = READ_ONCE(age);
	struct age_job_cfg *c;
	unsigned long flags;
	unsigned int n = 0;

	if (!head || !head->callback) {
		age_err("job head error\n");
		return GFX2D_PUT_JOB_ERR;
	}
	list_for_each_entry(c, &head->cfg_list, list) {
		c->status = GFX2D_STS_QUEUE;
		n++;
	}
	if (n != head->job_num || !n) {
		age_err("error job cnt mismatch(%u %u)\n", n, head->job_num);
		goto err;
	}
	if (!e || !mod_init || head->chip || head->eng) {
		age_err("job(%u %u): no engine\n", head->chip, head->eng);
		goto err;
	}
	spin_lock_irqsave(&e->lock, flags);
	if (e->dead || e->q_count == e->q_len) {
		spin_unlock_irqrestore(&e->lock, flags);
		age_err("queue full (%u) or engine going\n", e->q_len);
		goto err;
	}
	e->q[(e->q_head + e->q_count) % e->q_len] = head;
	e->q_count++;
	e->put_cnt++;
	spin_unlock_irqrestore(&e->lock, flags);
	queue_work(e->wq, &e->work);
	return GFX2D_PUT_JOB_OK;
err:
	age_put_job_err(head);
	return GFX2D_PUT_JOB_ERR;
}
EXPORT_SYMBOL(age_drv_ctl_put_job);

/* ---- /proc/kdrv_age ---- */

static int age_cmd_show(struct seq_file *m, void *v)
{
	seq_puts(m, "read cmd: echo [cmd] > cmd\n");
	seq_puts(m, "  ver        driver version\n");
	seq_puts(m, "  dump_info  engine state and counters (kernel log)\n");
	seq_puts(m, "  ll_list    the last link list (kernel log)\n");
	seq_puts(m, "  r <off>    read a register (kernel log)\n");
	seq_puts(m, "write cmd: echo w <off> <val> > cmd\n");
	return 0;
}

static int age_cmd_open(struct inode *inode, struct file *file)
{
	return single_open(file, age_cmd_show, NULL);
}

static void age_dump_info(struct age_eng *e)
{
	pr_info("kdrv_age: chip 0 eng 0 irq %d clk %s gating %d queue %u/%u\n", e->irq,
		e->clk_on ? "on" : "off", e->gating, e->q_count, e->q_len);
	pr_info("kdrv_age: put %u callback %u cfg done %u err %u timeouts %u op code errors %u\n",
		e->put_cnt, e->cb_cnt, e->cfg_done, e->cfg_err, e->timeouts, e->op_errs);
	pr_info("kdrv_age: ctrl 0x%08x sts 0x%08x ll_mode %u ll 0x%08x\n",
		age_rd(e, AGE_CTRL), age_rd(e, AGE_STS), age_rd(e, AGE_LL_MODE),
		age_rd(e, AGE_LL_ADDR));
}

static ssize_t age_cmd_write(struct file *file, const char __user *ubuf, size_t count,
			      loff_t *ppos)
{
	struct age_eng *e = PDE_DATA(file_inode(file));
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
	age_clk(e, true);
	if (!strcmp(argv[0], "ver")) {
		pr_info("kdrv_age Version: %s (open)\n", AGE_VERSION);
	} else if (!strcmp(argv[0], "dump_info")) {
		age_dump_info(e);
	} else if (!strcmp(argv[0], "ll_list")) {
		ll = e->ll_va;
		for (i = 0; i < e->ll_cmds; i++)
			pr_info("kdrv_age: ll[%d] %08x_%08x\n", i, ll[2 * i + 1], ll[2 * i]);
	} else if (argc == 2 && !strcmp(argv[0], "r") && !kstrtoul(argv[1], 0, &off) &&
		   off < AGE_REG_SIZE && !(off & 3)) {
		pr_info("kdrv_age: [0x%03lx] = 0x%08x\n", off, age_rd(e, off));
	} else if (argc == 3 && !strcmp(argv[0], "w") && !kstrtoul(argv[1], 0, &off) &&
		   off < AGE_REG_SIZE && !(off & 3) && !kstrtoul(argv[2], 0, &val)) {
		age_wr(e, off, val);
	} else {
		count = -EINVAL;
	}
	if (e->gating && !e->q_count)
		age_clk(e, false);
	mutex_unlock(&e->run_lock);
	return count;
}

static const struct proc_ops age_cmd_ops = {
	.proc_open = age_cmd_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = age_cmd_write,
	.proc_release = single_release,
};

static int age_util_show(struct seq_file *m, void *v)
{
	struct age_eng *e = m->private;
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

static int age_util_open(struct inode *inode, struct file *file)
{
	return single_open(file, age_util_show, PDE_DATA(inode));
}

static const struct proc_ops age_util_ops = {
	.proc_open = age_util_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int age_gating_show(struct seq_file *m, void *v)
{
	struct age_eng *e = m->private;

	seq_printf(m, "gating en = %d\n", e->gating);
	seq_puts(m, "command: echo <1:enable, 0:disable>\n");
	return 0;
}

static int age_gating_open(struct inode *inode, struct file *file)
{
	return single_open(file, age_gating_show, PDE_DATA(inode));
}

static ssize_t age_gating_write(struct file *file, const char __user *ubuf, size_t count,
				 loff_t *ppos)
{
	struct age_eng *e = PDE_DATA(file_inode(file));
	int v;

	if (kstrtoint_from_user(ubuf, count, 0, &v) || (v != 0 && v != 1))
		return -EINVAL;
	mutex_lock(&e->run_lock);
	e->gating = v;
	age_clk(e, !v || e->q_count);
	mutex_unlock(&e->run_lock);
	return count;
}

static const struct proc_ops age_gating_ops = {
	.proc_open = age_gating_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = age_gating_write,
	.proc_release = single_release,
};

/* ---- misc device (the vendor registers one; its ioctl does nothing) ---- */

static long age_misc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return 0;
}

static const struct file_operations age_misc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = age_misc_ioctl,
	NVT_COMPAT_PTR_IOCTL	/* does nothing either way */
};

static struct miscdevice age_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kdrv_age",
	.fops = &age_misc_fops,
};

/* ---- platform driver ---- */

static int age_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct age_eng *e;
	int ret;

	if (age) {
		dev_err(dev, "only one AGE\n");
		return -EBUSY;
	}
	e = devm_kzalloc(dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = dev;
	spin_lock_init(&e->lock);
	mutex_init(&e->run_lock);
	init_completion(&e->done);
	INIT_WORK(&e->work, age_work);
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
	/* the vendor asks for the clock named after the device, "f03a0000.age" */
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
	age_clk(e, true);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		goto err_clk;
	e->ll_va = dma_alloc_coherent(dev, AGE_LL_BYTES, &e->ll_pa, GFP_KERNEL);
	if (!e->ll_va) {
		ret = -ENOMEM;
		goto err_clk;
	}
	e->wq = alloc_ordered_workqueue("kdrv_age", WQ_HIGHPRI);
	if (!e->wq) {
		ret = -ENOMEM;
		goto err_ll;
	}
	age_hw_reset(e);
	ret = devm_request_irq(dev, e->irq, age_isr, 0, "age", e);
	if (ret)
		goto err_wq;

	e->proc = proc_mkdir("kdrv_age", NULL);
	if (!e->proc || !proc_create_data("cmd", 0644, e->proc, &age_cmd_ops, e) ||
	    !proc_create_data("utilization", 0444, e->proc, &age_util_ops, e) ||
	    !proc_create_data("gating_en", 0644, e->proc, &age_gating_ops, e)) {
		ret = -ENOMEM;
		goto err_proc;
	}
	e->util_mark_ns = ktime_get_ns();
	platform_set_drvdata(pdev, e);
	WRITE_ONCE(age, e);
	dev_info(dev, "AGE, irq %d, %u jobs queued at most%s\n", e->irq, e->q_len,
		 mod_init ? "" : " (mod_init=0: not started)");
	return 0;

err_proc:
	proc_remove(e->proc);
	devm_free_irq(dev, e->irq, e);
err_wq:
	destroy_workqueue(e->wq);
err_ll:
	dma_free_coherent(dev, AGE_LL_BYTES, e->ll_va, e->ll_pa);
err_clk:
	age_clk(e, false);
	if (e->clk)
		clk_unprepare(e->clk);
	return ret;
}

static int age_remove(struct platform_device *pdev)
{
	struct age_eng *e = platform_get_drvdata(pdev);
	unsigned long flags;

	spin_lock_irqsave(&e->lock, flags);
	e->dead = true;
	spin_unlock_irqrestore(&e->lock, flags);
	WRITE_ONCE(age, NULL);
	/* runs what is queued: every job still gets its callback */
	flush_workqueue(e->wq);
	destroy_workqueue(e->wq);
	proc_remove(e->proc);
	devm_free_irq(&pdev->dev, e->irq, e);
	dma_free_coherent(&pdev->dev, AGE_LL_BYTES, e->ll_va, e->ll_pa);
	age_clk(e, false);
	if (e->clk)
		clk_unprepare(e->clk);
	return 0;
}

static const struct of_device_id age_of_match[] = {
	{ .compatible = "nvt,age" },
	{ }
};
MODULE_DEVICE_TABLE(of, age_of_match);

static struct platform_driver age_driver = {
	.probe = age_probe,
	.remove = age_remove,
	.driver = {
		.name = "kdrv_age",
		.of_match_table = age_of_match,
	},
};

static int __init age_init(void)
{
	int ret;

	/*
	 * The job structures are kflow_gfx's and ours only; they keep the
	 * vendor AArch32 layout (32-bit engine addresses). The configuration
	 * is pinned in AArch32 only (the vendor AArch64 one has pointer-wide
	 * addresses, 0x138 bytes); the head is the vendor's in both widths
	 * (AArch64: 0x40, its kflow_gfx's cache).
	 */
	BUILD_BUG_ON(sizeof(struct age_src1) != 0x30);
	BUILD_BUG_ON(sizeof(struct age_src2) != 0x6c);
	BUILD_BUG_ON(sizeof(struct age_dst) != 0x28);
	BUILD_BUG_ON(sizeof(struct age_blend) != 0x2c);
	BUILD_BUG_ON(offsetof(struct age_job_cfg, status) != 0xf0);
#if !NVT_ABI_64
	BUILD_BUG_ON(sizeof(struct age_job_cfg) != 0xfc);
#endif
	BUILD_BUG_ON(sizeof(struct gfx2d_job_head) != NVT_ABI(0x28, 0x40));
	pr_info("kdrv_age Version: %s (open)\n", AGE_VERSION);
	ret = platform_driver_register(&age_driver);
	if (ret)
		return ret;
	ret = misc_register(&age_misc);
	if (ret)
		platform_driver_unregister(&age_driver);
	return ret;
}

static void __exit age_exit(void)
{
	misc_deregister(&age_misc);
	platform_driver_unregister(&age_driver);
}

module_init(age_init);
module_exit(age_exit);

MODULE_DESCRIPTION("NA51103 AGE 2D graphics engine (open kdrv_age)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(AGE_VERSION);
