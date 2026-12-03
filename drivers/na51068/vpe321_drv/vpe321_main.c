// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpe321_drv: NA51068's scaler, VPE321 ("nvt,vpe321"), the open
 * replacement of the vendor's hdal/kdrv_videoprocess/vpe321/vpe321_drv.ko.
 *
 * kflow_vpe hands it job lists (struct vpe321_job_list_s, the SDK's GPL
 * vpe321_drv.h) through kdrv_vpe321_trigger(); every job of a list becomes
 * one 12 KiB segment of register writes in a DMA-coherent buffer, the
 * segments are chained, the chain is fired once and its end interrupt
 * completes the whole list. kdrv_vpe321_get() is the column planner
 * kflow_vpe asks before it builds a job. See ../docs/vpe321.md.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/interrupt.h>
#include <linux/dma-mapping.h>
#include <linux/clk.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/random.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/delay.h>
#include "vpe321_logic.h"

#define VPE321_VERSION		"0.1.18"
#define VPE321_SEG_BYTES	(12 * 1024)
#define VPE321_POOL_BYTES	(1024 * 1024)
#define VPE321_MAX_JOBS		(VPE321_POOL_BYTES / VPE321_SEG_BYTES - 1)
#define VPE321_TIMEOUT		(HZ)

static int dbg;
module_param(dbg, int, 0644);
MODULE_PARM_DESC(dbg, "1: log every job list, 2: and dump each job's nonzero words");

struct vpe321_dev {
	struct device *dev;
	void __iomem *base;
	struct resource *mem;
	int irq;
	spinlock_t lock;		/* queue, current list, cfg */
	struct vos_list_head queue;	/* job lists (their drv_job_list) */
	struct vpe321_job_list_s *cur;	/* fired, waiting for its interrupt */
	struct tasklet_struct tasklet;
	struct timer_list timer;
	bool stopping;			/* remove(): nothing more is fired */
	void *pool;			/* the lists' segments */
	dma_addr_t pool_pa;
	struct vpe321_cfg cfg;
	/* /proc */
	u64 busy_ns, busy_since, util_since;
	u32 fired, done, errors, timeouts;
};

static struct vpe321_dev *vdev;	/* under vdev_lock: remove() frees it */
static DEFINE_SPINLOCK(vdev_lock);
static struct clk *vpe321_clk;
static struct proc_dir_entry *proc_root;

static u32 rd(struct vpe321_dev *d, u32 reg)
{
	return readl(d->base + reg);
}

static void wr(struct vpe321_dev *d, u32 reg, u32 val)
{
	writel(val, d->base + reg);
}

static void vpe321_printk(const char *fmt, ...)
{
	struct va_format vaf;
	va_list ap;

	va_start(ap, fmt);
	vaf.fmt = fmt;
	vaf.va = &ap;
	printk_ratelimited(KERN_ERR "[VPE321_ERR]: %pV", &vaf);
	va_end(ap);
}

/* ---- the queue -------------------------------------------------------- */

#define JL_OF(item) container_of(item, struct vpe321_job_list_s, drv_job_list)
#define JOB_OF(item) container_of(item, struct vpe321_config_s, config_list)

/* completes a list that is not (or no longer) on the engine */
static void finish(struct vpe321_job_list_s *jl, u32 ints, bool ok)
{
	struct vos_list_head *p;

	for (p = jl->job_list.next; p != &jl->job_list; p = p->next) {
		struct vpe321_config_s *j = JOB_OF(p);

		if (j->job_status != STATUS_READY)
			continue;
		if (ok) {
			j->job_status = STATUS_DONE;
			j->md_param.md_scene_status = !!(ints & VPE321_INT_MD_SCENE);
			j->md_param.md_tamper_status = !!(ints & VPE321_INT_MD_TAMPER);
		} else {
			j->job_status = STATUS_FIRE_FAIL;
		}
	}
	if (jl->callback)
		jl->callback(jl);
}

/* dbg=2: the job as kflow_vpe gave it, its nonzero words (offset:value) */
static void dump_job(struct vpe321_dev *d, const struct vpe321_config_s *j)
{
	const u32 *w = (const u32 *)j;
	char line[128] = "";
	int i, n = 0;

	for (i = 0; i < (int)(offsetof(struct vpe321_config_s, config_list) / 4); i++) {
		if (!w[i])
			continue;
		n += scnprintf(line + n, sizeof(line) - n, " %x:%x", i * 4, w[i]);
		if (n > 100) {
			pr_info("VJ%s\n", line);
			n = 0;
			line[0] = 0;
		}
	}
	pr_info("VJ%s .\n", line);
}

/* a list that never reached the engine */
static void fail_all(struct vpe321_job_list_s *jl)
{
	struct vos_list_head *p;

	for (p = jl->job_list.next; p != &jl->job_list; p = p->next)
		JOB_OF(p)->job_status = STATUS_FIRE_FAIL;
	if (jl->callback)
		jl->callback(jl);
}

/*
 * Builds and fires the first queued list, or completes it at once if
 * none of its jobs can run. Called with the lock held; returns a list to
 * complete outside the lock, if any.
 */
static struct vpe321_job_list_s *start_next(struct vpe321_dev *d)
{
	struct vpe321_job_list_s *jl;
	struct vos_list_head *p;
	u32 *seg, *last = NULL;
	int n = 0;
	bool abort = false;

	if (d->cur || d->stopping || vos_list_empty(&d->queue))
		return NULL;
	jl = JL_OF(d->queue.next);
	vos_list_del(&jl->drv_job_list);
	memset(&d->cfg, 0, sizeof(d->cfg));	/* once per list, as the vendor */
	for (p = jl->job_list.next; p != &jl->job_list; p = p->next) {
		struct vpe321_config_s *j = JOB_OF(p);
		struct vpe321_ll ll;
		u32 seed[3];

		j->job_status = STATUS_NONE;
		if (abort)
			continue;
		if (dbg > 1)
			dump_job(d, j);
		if (vpe321_job_check(j)) {
			j->job_status = STATUS_PARAM_FAIL;
			continue;
		}
		if (n >= VPE321_MAX_JOBS) {
			vpe321_printk("job list longer than %d jobs\n", VPE321_MAX_JOBS);
			j->job_status = STATUS_PARAM_FAIL;
			continue;
		}
		seg = d->pool + n * VPE321_SEG_BYTES;
		ll.w = seg;
		ll.n = 0;
		ll.max = VPE321_SEG_BYTES / 4 - 2;	/* room for the next/end */
		seed[0] = prandom_u32();
		seed[1] = prandom_u32();
		seed[2] = prandom_u32();
		if (vpe321_job_build(&d->cfg, j, &ll, seed)) {
			/*
			 * the hardware checks give up the whole list (vendor);
			 * unlike the vendor, nothing is reported done that did
			 * not run
			 */
			j->job_status = STATUS_PARAM_FAIL;
			abort = true;
			continue;
		}
		if (last) {	/* the previous segment continues here */
			dma_addr_t pa = d->pool_pa + n * VPE321_SEG_BYTES;

			last[0] = VPE321_LL_NEXT_LO(pa);
			last[1] = VPE321_LL_NEXT(pa);
		}
		last = seg + ll.n;
		last[0] = 1;	/* the end, job id 1 */
		last[1] = 0;
		j->job_status = STATUS_READY;
		n++;
	}
	if (abort || !n) {
		for (p = jl->job_list.next; p != &jl->job_list; p = p->next)
			if (JOB_OF(p)->job_status == STATUS_READY)
				JOB_OF(p)->job_status = STATUS_PARAM_FAIL;
		return jl;
	}
	wmb();
	d->cur = jl;
	d->fired++;
	d->busy_since = ktime_get_ns();
	if (dbg)
		pr_info("vpe321: list of %d jobs at %pad\n", n, &d->pool_pa);
	wr(d, VPE321_REG_INTS, VPE321_INT_FRAME_DONE | VPE321_INT_LL_DONE);
	wr(d, VPE321_REG_INTEN, VPE321_INT_LL_DONE);
	wr(d, VPE321_REG_LLADDR, d->pool_pa);
	wr(d, VPE321_REG_GLOCTL, VPE321_GLOCTL_LLFIRE);
	mod_timer(&d->timer, jiffies + VPE321_TIMEOUT);
	return NULL;
}

static void vpe321_tasklet(unsigned long data)
{
	struct vpe321_dev *d = (struct vpe321_dev *)data;

	for (;;) {
		struct vpe321_job_list_s *jl;
		unsigned long flags;

		spin_lock_irqsave(&d->lock, flags);
		jl = start_next(d);
		spin_unlock_irqrestore(&d->lock, flags);
		if (!jl)
			break;
		finish(jl, 0, false);
	}
}

/* the engine back to idle after an error or a timeout */
static void vpe321_reset(struct vpe321_dev *d)
{
	wr(d, VPE321_REG_INTS, 0);
	wr(d, VPE321_REG_GLOCTL, VPE321_GLOCTL_RESET | VPE321_GLOCTL_DMA0_DIS);
	wr(d, VPE321_REG_GLOCTL, 0);
	wr(d, VPE321_REG_INTS, 0);
}

static struct vpe321_job_list_s *take_cur(struct vpe321_dev *d)
{
	struct vpe321_job_list_s *jl = d->cur;

	d->cur = NULL;
	if (jl)
		d->busy_ns += ktime_get_ns() - d->busy_since;
	return jl;
}

static irqreturn_t vpe321_isr(int irq, void *data)
{
	struct vpe321_dev *d = data;
	struct vpe321_job_list_s *jl;
	u32 ints = rd(d, VPE321_REG_INTS);
	bool ok = !(ints & VPE321_INT_ERRORS);

	if (!ints)
		return IRQ_NONE;
	spin_lock(&d->lock);
	if (ok) {
		wr(d, VPE321_REG_INTS, ints);
	} else {
		vpe321_printk("VPE DMA error %x\n", ints);
		d->errors++;
		vpe321_reset(d);
	}
	if (!ok || (ints & VPE321_INT_LL_DONE)) {
		jl = take_cur(d);
		del_timer(&d->timer);
	} else {
		jl = NULL;
	}
	spin_unlock(&d->lock);
	if (jl) {
		d->done++;
		finish(jl, ints, ok);
	}
	tasklet_schedule(&d->tasklet);
	return IRQ_HANDLED;
}

static void vpe321_timeout(struct timer_list *t)
{
	struct vpe321_dev *d = from_timer(d, t, timer);
	struct vpe321_job_list_s *jl;
	unsigned long flags;

	spin_lock_irqsave(&d->lock, flags);
	jl = take_cur(d);
	if (jl) {
		vpe321_printk("job list timed out (status %#x)\n", rd(d, VPE321_REG_INTS));
		d->timeouts++;
		vpe321_reset(d);
	}
	spin_unlock_irqrestore(&d->lock, flags);
	if (jl)
		finish(jl, 0, false);
	tasklet_schedule(&d->tasklet);
}

/* ---- the interface kflow_vpe uses -------------------------------------- */

int kdrv_vpe321_trigger(u32 handle, struct vpe321_job_list_s *jl)
{
	struct vpe321_dev *d;
	unsigned long flags;

	if (!jl)
		return -EINVAL;
	/* admitted under vdev_lock, so remove() fails every list it queued */
	spin_lock_irqsave(&vdev_lock, flags);
	d = vdev;
	if (d) {
		spin_lock(&d->lock);
		vos_list_add_tail(&jl->drv_job_list, &d->queue);
		spin_unlock(&d->lock);
		tasklet_schedule(&d->tasklet);
	}
	spin_unlock_irqrestore(&vdev_lock, flags);
	if (!d)
		fail_all(jl);
	return 0;
}
EXPORT_SYMBOL(kdrv_vpe321_trigger);

int kdrv_vpe321_get(u32 handle, u32 parm_id, struct col_info_get_s *col_info_get)
{
	if (!col_info_get)
		return -EINVAL;
	return vpe321_column_cal(col_info_get);
}
EXPORT_SYMBOL(kdrv_vpe321_get);

/* ---- /proc/kdrv_vpe321 ----------------------------------------------------- */

static int util_show(struct seq_file *m, void *v)
{
	struct vpe321_dev *d;
	unsigned long flags;
	u64 now = ktime_get_ns(), busy = 0, span = 0;
	int util = 0;

	spin_lock_irqsave(&vdev_lock, flags);
	d = vdev;
	if (d) {
		spin_lock(&d->lock);
		busy = d->busy_ns + (d->cur ? now - d->busy_since : 0);
		span = now - d->util_since;
		d->busy_ns = 0;
		d->util_since = now;
		if (d->cur)
			d->busy_since = now;
		spin_unlock(&d->lock);
	}
	spin_unlock_irqrestore(&vdev_lock, flags);
	if (span)
		util = div64_u64(busy * 100, span);
	seq_printf(m, "VPE321 drv util: %d\n", util);
	return 0;
}

static int util_open(struct inode *inode, struct file *file)
{
	return single_open(file, util_show, NULL);
}

static const struct proc_ops util_ops = {
	.proc_open = util_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int gating_en;

static int gating_show(struct seq_file *m, void *v)
{
	seq_printf(m, "vpe321 gating_en = %d\n", gating_en);
	return 0;
}

static int gating_open(struct inode *inode, struct file *file)
{
	return single_open(file, gating_show, NULL);
}

static ssize_t gating_write(struct file *file, const char __user *buf, size_t len,
			    loff_t *pos)
{
	int v;

	if (kstrtoint_from_user(buf, len, 0, &v))
		return -EINVAL;
	gating_en = v > 1 ? 1 : v;	/* accepted; the clock stays on */
	return len;
}

static const struct proc_ops gating_ops = {
	.proc_open = gating_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = gating_write,
};

/* ---- platform driver ------------------------------------------------------- */

static int vpe321_probe(struct platform_device *pdev)
{
	struct vpe321_dev *d;
	unsigned long flags;
	int ret;

	d = devm_kzalloc(&pdev->dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->dev = &pdev->dev;
	spin_lock_init(&d->lock);
	VOS_INIT_LIST_HEAD(&d->queue);
	tasklet_init(&d->tasklet, vpe321_tasklet, (unsigned long)d);
	timer_setup(&d->timer, vpe321_timeout, 0);
	d->mem = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	d->irq = platform_get_irq(pdev, 0);
	if (!d->mem || d->irq < 0) {
		dev_err(&pdev->dev, "no registers or interrupt\n");
		return -ENODEV;
	}
	d->base = devm_ioremap_resource(&pdev->dev, d->mem);
	if (IS_ERR(d->base))
		return PTR_ERR(d->base);
	if (dma_set_coherent_mask(&pdev->dev, DMA_BIT_MASK(32)))
		dev_warn(&pdev->dev, "no 32-bit DMA mask\n");
	d->pool = dma_alloc_coherent(&pdev->dev, VPE321_POOL_BYTES, &d->pool_pa, GFP_KERNEL);
	if (!d->pool)
		return -ENOMEM;
	d->util_since = ktime_get_ns();
	ret = request_irq(d->irq, vpe321_isr, 0, "kdrv_vpe321", d);
	if (ret) {
		dev_err(&pdev->dev, "irq %d: %d\n", d->irq, ret);
		dma_free_coherent(&pdev->dev, VPE321_POOL_BYTES, d->pool, d->pool_pa);
		return ret;
	}
	platform_set_drvdata(pdev, d);
	dev_info(&pdev->dev, "VPE321 %#x at %pa, irq %d\n", rd(d, VPE321_REG_VERSION),
		 &d->mem->start, d->irq);
	wr(d, VPE321_REG_INTS, VPE321_INT_FRAME_DONE | VPE321_INT_LL_DONE);
	wr(d, VPE321_REG_INTEN, VPE321_INT_LL_DONE);
	spin_lock_irqsave(&vdev_lock, flags);
	vdev = d;
	spin_unlock_irqrestore(&vdev_lock, flags);
	return 0;
}

static int vpe321_remove(struct platform_device *pdev)
{
	struct vpe321_dev *d = platform_get_drvdata(pdev);
	struct vpe321_job_list_s *jl;
	struct vos_list_head q;
	unsigned long flags;
	int i;

	/* no list is admitted from here on, none fired */
	spin_lock_irqsave(&vdev_lock, flags);
	vdev = NULL;
	spin_lock(&d->lock);
	d->stopping = true;
	spin_unlock(&d->lock);
	spin_unlock_irqrestore(&vdev_lock, flags);
	/* the list on the engine gets a second to finish */
	for (i = 0; i < 100 && READ_ONCE(d->cur); i++)
		msleep(10);
	free_irq(d->irq, d);
	del_timer_sync(&d->timer);
	tasklet_kill(&d->tasklet);	/* it fires nothing now, nor arms the timer */
	spin_lock_irqsave(&d->lock, flags);
	jl = take_cur(d);
	VOS_INIT_LIST_HEAD(&q);
	while (!vos_list_empty(&d->queue)) {
		struct vos_list_head *p = d->queue.next;

		vos_list_del(p);
		vos_list_add_tail(p, &q);
	}
	spin_unlock_irqrestore(&d->lock, flags);
	if (jl) {
		vpe321_reset(d);
		finish(jl, 0, false);
	}
	/* queued lists are failed: their owners must not wait */
	while (!vos_list_empty(&q)) {
		jl = JL_OF(q.next);
		vos_list_del(&jl->drv_job_list);
		fail_all(jl);
	}
	wr(d, VPE321_REG_INTEN, 0);
	dma_free_coherent(&pdev->dev, VPE321_POOL_BYTES, d->pool, d->pool_pa);
	return 0;
}

static const struct of_device_id vpe321_of_match[] = {
	{ .compatible = "nvt,vpe321" },
	{ }
};
MODULE_DEVICE_TABLE(of, vpe321_of_match);

static struct platform_driver vpe321_driver = {
	.probe = vpe321_probe,
	.remove = vpe321_remove,
	.driver = {
		.name = "vpe321_drv",
		.of_match_table = vpe321_of_match,
	},
};

static int __init vpe321_init(void)
{
	int ret;

	vpe321_log = vpe321_printk;
	vpe321_clk = clk_get(NULL, "vpe_clk");
	if (IS_ERR(vpe321_clk)) {
		pr_warn("vpe321: no vpe_clk (%ld)\n", PTR_ERR(vpe321_clk));
		vpe321_clk = NULL;
	} else if (clk_prepare_enable(vpe321_clk)) {
		clk_put(vpe321_clk);
		vpe321_clk = NULL;
	}
	ret = platform_driver_register(&vpe321_driver);
	if (ret)
		goto err;
	proc_root = proc_mkdir("kdrv_vpe321", NULL);
	if (proc_root) {
		proc_create_data("gating_en", 0644, proc_root, &gating_ops, NULL);
		proc_create_data("util", 0444, proc_root, &util_ops, NULL);
	}
	return 0;
err:
	if (vpe321_clk) {
		clk_disable_unprepare(vpe321_clk);
		clk_put(vpe321_clk);
	}
	return ret;
}

static void __exit vpe321_exit(void)
{
	proc_remove(proc_root);
	platform_driver_unregister(&vpe321_driver);
	if (vpe321_clk) {
		clk_disable_unprepare(vpe321_clk);
		clk_put(vpe321_clk);
	}
}

module_init(vpe321_init);
module_exit(vpe321_exit);
MODULE_AUTHOR("OpenIPC");
MODULE_DESCRIPTION("NA51068 VPE321 (scaler) driver, open replacement of vpe321_drv.ko");
MODULE_LICENSE("GPL");
MODULE_VERSION(VPE321_VERSION);
