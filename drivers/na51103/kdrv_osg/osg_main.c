// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_osg: driver for the NA51103 OSG engine (osg@f0300000,
 * "nvt,nvt_osg"), which blends graphics (ARGB1555/8888 or 1/2/4-bit
 * palette pictures), solid or hollow masks and mosaic blocks into YUV
 * pictures in DDR. Its user on these boards is open_kflow_osg, through
 * osg_drv_ctl_put_job().
 *
 * A put job is a head of job cfgs (one drawing operation each). The
 * driver keeps a FIFO of heads per engine and turns the cfgs of the head
 * in front into a link list of register writes (docs/osg.md), as many as
 * fit the list buffer; writing the list's address starts the engine, and
 * the done interrupt ends the list. Then the next list of the head, or
 * the next head, is started, and the finished head's callback runs (in
 * process context: the IRQ thread or a work item). A list that does not
 * end within a second, or that ends with an error status, resets the
 * engine and fails its cfgs. fire_mode=0 runs every job by single fire
 * instead (registers written directly, GLB FIRE).
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <nvt_compat.h>
#include <nvt_abi.h>
#include "osg_logic.h"
#include "osg_int.h"

#define OSG_VERSION_STR		"2.09.08-open"

static int fire_mode = 1;
module_param(fire_mode, int, 0444);
MODULE_PARM_DESC(fire_mode, "engine trigger mode (1 link list, 0 single fire)");
static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");
int osg_debug_level = 2;
module_param_named(debug_level, osg_debug_level, int, 0644);
MODULE_PARM_DESC(debug_level, "Debug message level");
static int graphic_blend_opt = 1;
module_param(graphic_blend_opt, int, 0444);
MODULE_PARM_DESC(graphic_blend_opt, "graphic_blend_opt");
static int graphic_drop;
module_param(graphic_drop, int, 0644);
MODULE_PARM_DESC(graphic_drop, "graphic_drop");
static int gating_en = 1;
#ifndef OSG_GATING_PARAM_ELSEWHERE	/* NA51068 names it osg_sw_gate */
module_param(gating_en, int, 0644);
MODULE_PARM_DESC(gating_en, "1 for enable sw auto gating, 0 for always release.");
#endif

u16 osg_max_eng_num = 1;		/* the vendor's max_eng_num */
#define OSG_INT_MODE		1	/* done interrupt once per list */

#define OSG_LL_BUF_SIZE		(32 * 1024)
#define OSG_LL_CMDS		(OSG_LL_BUF_SIZE / sizeof(struct osg_ll_cmd))
#define OSG_TIMEOUT		msecs_to_jiffies(1000)

/* a head queued at an engine */
struct osg_ctx {
	struct list_head node;
	struct osg_drv_job_head *head;
	struct osg_drv_job_cfg *first;	/* first cfg of the list in the engine */
	struct osg_drv_job_cfg *cur;	/* next cfg to put in a list, NULL: all listed */
	u32 seg;			/* next segment of cur */
};

struct osg_eng {
	struct device *dev;
	u32 id;
	void __iomem *base;
	int irq;
	struct clk *clk;
	bool clk_on;
	char irq_name[16];

	spinlock_t lock;		/* everything below */
	u32 glb_base;
	bool ll_mode;
	struct osg_ll_cmd *ll;		/* list buffer, coherent */
	dma_addr_t ll_pa;
	struct list_head queue;		/* osg_ctx, front one in the engine */
	struct list_head done;		/* osg_ctx whose callback is due */
	struct osg_ctx *ctx;		/* running, or NULL */
	bool running;
	u32 irq_sts;			/* from the hard handler */
	struct timer_list timer;
	unsigned int seq;		/* fire count, for the timer */
	struct work_struct done_work;
	struct mutex cb_lock;		/* callbacks run in order */

	/* counters for /proc */
	u32 put_cnt, cb_cnt, fire_cnt, irq_cnt, err_cnt, tmo_cnt, cfg_done, cfg_err;
};

static struct osg_eng *engines[OSG_MAX_ENG];
static DEFINE_SPINLOCK(engines_lock);

static struct osg_eng *osg_get_eng(u32 chip, u32 eng)
{
	u32 idx;

	if (eng >= osg_max_eng_num)
		return NULL;
	idx = chip * osg_max_eng_num + eng;
	return idx < OSG_MAX_ENG ? READ_ONCE(engines[idx]) : NULL;
}

int osg_engine_count(void)
{
	int i, n = 0;

	for (i = 0; i < OSG_MAX_ENG; i++)
		if (READ_ONCE(engines[i]))
			n++;
	return n;
}

bool osg_engine_present(u32 chip, u32 eng)
{
	return osg_get_eng(chip, eng) != NULL;
}

static u32 osg_rd(struct osg_eng *e, u32 off)
{
	return readl(e->base + off);
}

static void osg_wr(struct osg_eng *e, u32 off, u32 val)
{
	osg_dbg("eng%u [0x%03x] = 0x%08x\n", e->id, off, val);
	writel(val, e->base + off);
}

/* lock held */
static void osg_clk_on(struct osg_eng *e)
{
	if (e->clk && !e->clk_on && !clk_enable(e->clk))
		e->clk_on = true;
}

static void osg_clk_idle(struct osg_eng *e)
{
	if (gating_en && e->clk && e->clk_on && !e->running) {
		clk_disable(e->clk);
		e->clk_on = false;
	}
}

/* registers the engine needs after reset; lock held, clock on */
static void osg_hw_init(struct osg_eng *e)
{
	osg_wr(e, OSG_GLB, 0);
	osg_wr(e, OSG_GLB, OSG_GLB_EN);
	osg_wr(e, OSG_GLB, e->glb_base);
	osg_wr(e, OSG_BLEND_OPT, (graphic_blend_opt & 1) << 8);
	osg_wr(e, OSG_CST0, OSG_CST0_VAL);
	osg_wr(e, OSG_CST1, OSG_CST1_VAL);
	osg_wr(e, OSG_CST2, OSG_CST2_VAL);
	osg_wr(e, OSG_INTSTS, osg_rd(e, OSG_INTSTS));
}

/* stop a stuck or failed engine: DMA off, wait for idle, software reset */
static void osg_hw_reset(struct osg_eng *e)
{
	int i;

	osg_wr(e, OSG_GLB, osg_rd(e, OSG_GLB) | OSG_GLB_DMA_DIS);
	for (i = 0; i < 100 && !(osg_rd(e, OSG_STATUS0) & 1); i++)
		udelay(10);
	osg_wr(e, OSG_GLB, osg_rd(e, OSG_GLB) | OSG_GLB_EN | OSG_GLB_SW_RESET);
	osg_hw_init(e);
}

static struct osg_drv_job_cfg *osg_next_cfg(struct osg_drv_job_head *h,
					    struct osg_drv_job_cfg *c)
{
	if (c->list.next == &h->job_list_root)
		return NULL;
	return list_entry(c->list.next, struct osg_drv_job_cfg, list);
}

/* move cur past cfgs that will not run */
static void osg_skip_bad(struct osg_ctx *x)
{
	while (x->cur && x->cur->sts == OSG_DRV_STS_ERROR) {
		x->cur = osg_next_cfg(x->head, x->cur);
		x->seg = 0;
	}
}

/*
 * Put the next cfgs of x into a list (or, in single mode, program the next
 * segment) and start the engine. False if nothing was left to run. Lock held.
 */
static bool osg_fire(struct osg_eng *e, struct osg_ctx *x)
{
	struct osg_drv_job_cfg *c;
	u32 k = 0;

	osg_skip_bad(x);
	if (!x->cur)
		return false;
	x->first = x->cur;
	osg_clk_on(e);
	if (e->ll_mode) {
		while ((c = x->cur)) {
			u32 nseg = osg_cfg_segments(c);

			if (c->sts == OSG_DRV_STS_ERROR) {
				x->cur = osg_next_cfg(x->head, c);
				x->seg = 0;
				continue;
			}
			if (k + OSG_MAX_CMDS_PER_SEG + 1 > OSG_LL_CMDS)
				break;		/* list full */
			while (x->seg < nseg && k + OSG_MAX_CMDS_PER_SEG + 1 <= OSG_LL_CMDS) {
				k += osg_ll_job(c, x->seg, e->glb_base, graphic_drop, &e->ll[k]);
				x->seg++;
			}
			c->sts = OSG_DRV_STS_PROC;
			if (x->seg < nseg)
				break;		/* list full in the middle of a mosaic window */
			x->cur = osg_next_cfg(x->head, c);
			x->seg = 0;
		}
		osg_ll_end(&e->ll[k], OSG_LL_END_TAG(e->fire_cnt));
		wmb();
		if (OSG_HAS_ADDR_H)
			osg_wr(e, OSG_LL_ADDR_H, 0);
		osg_wr(e, OSG_LL_ADDR, (u32)e->ll_pa & ~7u);
	} else {
		struct osg_reg_write w[OSG_MAX_WRITES];
		int i, n, rot;
		u32 glb;

		c = x->cur;
		n = osg_job_writes(c, x->seg, e->glb_base, graphic_drop, w, &rot);
		for (i = 0; i < n; i++)
			osg_wr(e, w[i].off, w[i].val);
		c->sts = OSG_DRV_STS_PROC;
		if (++x->seg >= osg_cfg_segments(c)) {
			x->cur = osg_next_cfg(x->head, c);
			x->seg = 0;
		}
		glb = osg_rd(e, OSG_GLB) & ~(OSG_GLB_FIRE | OSG_GLB_GRAPH_ROT);
		if (rot)
			glb |= OSG_GLB_GRAPH_ROT;
		osg_wr(e, OSG_GLB, glb | OSG_GLB_FIRE);
	}
	e->running = true;
	e->fire_cnt++;
	e->seq++;
	mod_timer(&e->timer, jiffies + OSG_TIMEOUT);
	return true;
}

/* start the next head if the engine is idle; lock held */
static void osg_kick(struct osg_eng *e)
{
	struct osg_ctx *x;
	bool done = false;

	while (!e->running && !list_empty(&e->queue)) {
		x = list_first_entry(&e->queue, struct osg_ctx, node);
		e->ctx = x;
		if (osg_fire(e, x))
			break;
		/* nothing left to draw: finished */
		e->ctx = NULL;
		list_move_tail(&x->node, &e->done);
		done = true;
	}
	if (!e->running)
		osg_clk_idle(e);
	if (done)
		schedule_work(&e->done_work);
}

/* the running list (or single job) ended, ok or not; lock held */
static void osg_list_end(struct osg_eng *e, bool ok)
{
	struct osg_ctx *x = e->ctx;
	struct osg_drv_job_cfg *c;

	del_timer(&e->timer);
	e->running = false;
	if (!x)
		return;
	for (c = x->first; c && c != x->cur; c = osg_next_cfg(x->head, c)) {
		if (c->sts != OSG_DRV_STS_PROC)
			continue;
		c->sts = ok ? OSG_DRV_STS_DONE : OSG_DRV_STS_ERROR;
		if (ok)
			e->cfg_done++;
		else
			e->cfg_err++;
	}
	/* a cfg whose segments did not all run yet */
	if (x->cur && x->seg) {
		if (!ok) {
			x->cur->sts = OSG_DRV_STS_ERROR;
			e->cfg_err++;
			x->cur = osg_next_cfg(x->head, x->cur);
			x->seg = 0;
		}
	}
	x->first = x->cur;
	if (osg_fire(e, x))
		return;
	e->ctx = NULL;
	list_move_tail(&x->node, &e->done);
}

static void osg_run_callbacks(struct osg_eng *e)
{
	struct osg_ctx *x;
	unsigned long flags;

	mutex_lock(&e->cb_lock);
	for (;;) {
		spin_lock_irqsave(&e->lock, flags);
		x = list_first_entry_or_null(&e->done, struct osg_ctx, node);
		if (x) {
			list_del(&x->node);
			e->cb_cnt++;
		}
		spin_unlock_irqrestore(&e->lock, flags);
		if (!x)
			break;
		x->head->callback(x->head);
		kfree(x);
	}
	mutex_unlock(&e->cb_lock);
}

static void osg_done_work(struct work_struct *w)
{
	osg_run_callbacks(container_of(w, struct osg_eng, done_work));
}

static irqreturn_t osg_isr(int irq, void *data)
{
	struct osg_eng *e = data;
	u32 sts;

	spin_lock(&e->lock);
	if (!e->clk_on) {
		spin_unlock(&e->lock);
		return IRQ_NONE;
	}
	sts = osg_rd(e, OSG_INTSTS);
	if (!sts) {
		spin_unlock(&e->lock);
		return IRQ_NONE;
	}
	osg_wr(e, OSG_INTSTS, sts);
	e->irq_sts |= sts;
	e->irq_cnt++;
	spin_unlock(&e->lock);
	return IRQ_WAKE_THREAD;
}

static irqreturn_t osg_thread(int irq, void *data)
{
	struct osg_eng *e = data;
	unsigned long flags;
	u32 sts, glb;

	spin_lock_irqsave(&e->lock, flags);
	sts = e->irq_sts;
	e->irq_sts = 0;
	if (!e->running) {
		if (sts)
			osg_info("eng%u: status 0x%x while idle\n", e->id, sts);
	} else if (sts & OSG_INT_ERRS) {
		osg_err("eng%u: engine error, status 0x%x, GLB 0x%08x\n", e->id, sts,
			osg_rd(e, OSG_GLB));
		e->err_cnt++;
		osg_hw_reset(e);
		osg_list_end(e, false);
	} else if (sts & OSG_INT_DONE) {
		glb = osg_rd(e, OSG_GLB);
		if (!e->ll_mode && (glb & OSG_GLB_GRAPH_ROT)) {
			/* rotation pass done: now the blend pass */
			osg_wr(e, OSG_GLB, (glb & ~(OSG_GLB_GRAPH_ROT | OSG_GLB_FIRE)) |
				OSG_GLB_FIRE);
			mod_timer(&e->timer, jiffies + OSG_TIMEOUT);
		} else {
			osg_list_end(e, true);
		}
	}
	osg_kick(e);
	spin_unlock_irqrestore(&e->lock, flags);
	osg_run_callbacks(e);
	return IRQ_HANDLED;
}

static void osg_timeout(struct timer_list *t)
{
	struct osg_eng *e = from_timer(e, t, timer);
	unsigned long flags;

	spin_lock_irqsave(&e->lock, flags);
	if (e->running) {
		osg_err("eng%u: list %u did not end, resetting the engine\n", e->id, e->seq);
		e->tmo_cnt++;
		osg_hw_reset(e);
		osg_list_end(e, false);
		osg_kick(e);
		schedule_work(&e->done_work);
	}
	spin_unlock_irqrestore(&e->lock, flags);
}

enum osg_drv_sts osg_drv_ctl_put_job(struct osg_drv_job_head *head)
{
	struct osg_drv_job_cfg *c;
	struct osg_eng *e;
	struct osg_ctx *x;
	unsigned long flags;
	const char *why;
	u32 n = 0;

	if (!head || !head->callback) {
		osg_err("no head or no callback\n");
		return OSG_DRV_STS_ERROR;
	}
	if (!head->job_list_root.next || list_empty(&head->job_list_root)) {
		osg_err("head %u without jobs\n", head->id);
		return OSG_DRV_STS_ERROR;
	}
	list_for_each_entry(c, &head->job_list_root, list)
		n++;
	if (n != head->num) {
		osg_err("head %u: %u jobs listed, num %u\n", head->id, n, head->num);
		return OSG_DRV_STS_ERROR;
	}
	e = osg_get_eng(head->chip, head->eng);
	if (!e) {
		osg_err("no engine %u/%u\n", head->chip, head->eng);
		return OSG_DRV_STS_ERROR;
	}
	x = kzalloc(sizeof(*x), GFP_ATOMIC);
	if (!x)
		return OSG_DRV_STS_ERROR;
	x->head = head;
	x->cur = list_first_entry(&head->job_list_root, struct osg_drv_job_cfg, list);
	list_for_each_entry(c, &head->job_list_root, list) {
		why = osg_cfg_check(c);
		if (why) {
			osg_err("head %u: op %u job refused: %s\n", head->id, c->op, why);
			c->sts = OSG_DRV_STS_ERROR;
		} else {
			c->sts = OSG_DRV_STS_QUEUE;
		}
	}
	spin_lock_irqsave(&e->lock, flags);
	e->put_cnt++;
	list_add_tail(&x->node, &e->queue);
	osg_kick(e);
	spin_unlock_irqrestore(&e->lock, flags);
	return OSG_DRV_STS_OK;
}
EXPORT_SYMBOL(osg_drv_ctl_put_job);

UINT32 osg_drv_uti_cal_rot_buf_size(UINT32 src_fmt, UINT32 w, UINT32 h)
{
	if (src_fmt >= OSG_SRC_FMT_MAX) {
		osg_err("source format %u\n", src_fmt);
		return 0;
	}
	return osg_rot_buf_size(src_fmt, w, h);
}
EXPORT_SYMBOL(osg_drv_uti_cal_rot_buf_size);

/* ---- /proc/kdrv_osg ---- */

static struct proc_dir_entry *osg_proc_dir;

static int osg_version_show(struct seq_file *m, void *v)
{
	seq_printf(m, "kdrv_osg version %s\n", OSG_VERSION_STR);
	return 0;
}

static int osg_info_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	struct osg_eng *e;
	struct osg_ctx *x;
	int i, q;

	seq_printf(m, "fire_mode %d gating_en %d graphic_drop %d graphic_blend_opt %d\n",
		   fire_mode, gating_en, graphic_drop, graphic_blend_opt);
	for (i = 0; i < OSG_MAX_ENG; i++) {
		e = READ_ONCE(engines[i]);
		if (!e)
			continue;
		spin_lock_irqsave(&e->lock, flags);
		q = 0;
		list_for_each_entry(x, &e->queue, node)
			q++;
		seq_printf(m, "eng%u: irq %d %s, %s, queued %d\n", e->id, e->irq,
			   e->ll_mode ? "link list" : "single fire",
			   e->running ? "running" : "idle", q);
		seq_printf(m, "  put %u callback %u fire %u irq %u error %u timeout %u\n",
			   e->put_cnt, e->cb_cnt, e->fire_cnt, e->irq_cnt, e->err_cnt, e->tmo_cnt);
		seq_printf(m, "  jobs done %u failed %u\n", e->cfg_done, e->cfg_err);
		spin_unlock_irqrestore(&e->lock, flags);
	}
	return 0;
}

static int osg_help_show(struct seq_file *m, void *v)
{
	seq_puts(m, "echo r reg <offset> > cmd          read a register (kernel log)\n");
	seq_puts(m, "echo w reg <offset> <value> > cmd  write a register\n");
	return 0;
}

static ssize_t osg_cmd_write(struct file *file, const char __user *ubuf, size_t count,
			     loff_t *ppos)
{
	char buf[64], *p = buf, *argv[4] = { NULL };
	unsigned long off, val, flags;
	struct osg_eng *e = osg_get_eng(0, 0);
	int argc = 0;

	if (!e)
		return -ENODEV;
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
	if (argc < 3 || strcmp(argv[1], "reg") || kstrtoul(argv[2], 0, &off) ||
	    off >= OSG_REG_SIZE || (off & 3))
		return -EINVAL;
	if (!strcmp(argv[0], "r") && argc == 3) {
		spin_lock_irqsave(&e->lock, flags);
		osg_clk_on(e);
		val = osg_rd(e, off);
		osg_clk_idle(e);
		spin_unlock_irqrestore(&e->lock, flags);
		pr_info("kdrv_osg: [0x%03lx] = 0x%08lx\n", off, val);
		return count;
	}
	if (!strcmp(argv[0], "w") && argc == 4 && !kstrtoul(argv[3], 0, &val)) {
		spin_lock_irqsave(&e->lock, flags);
		osg_clk_on(e);
		osg_wr(e, off, val);
		osg_clk_idle(e);
		spin_unlock_irqrestore(&e->lock, flags);
		return count;
	}
	return -EINVAL;
}

static int osg_cmd_show(struct seq_file *m, void *v)
{
	return osg_help_show(m, v);
}

static int osg_cmd_open(struct inode *inode, struct file *file)
{
	return single_open(file, osg_cmd_show, NULL);
}

static const struct proc_ops osg_cmd_ops = {
	.proc_open = osg_cmd_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = osg_cmd_write,
	.proc_release = single_release,
};

static int osg_dbg_level_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", osg_debug_level);
	return 0;
}

static int osg_dbg_level_open(struct inode *inode, struct file *file)
{
	return single_open(file, osg_dbg_level_show, NULL);
}

static ssize_t osg_dbg_level_write(struct file *file, const char __user *ubuf, size_t count,
				   loff_t *ppos)
{
	int v, ret = kstrtoint_from_user(ubuf, count, 0, &v);

	if (ret)
		return ret;
	osg_debug_level = v;
	return count;
}

static const struct proc_ops osg_dbg_level_ops = {
	.proc_open = osg_dbg_level_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = osg_dbg_level_write,
	.proc_release = single_release,
};

static int osg_proc_init(void)
{
	osg_proc_dir = proc_mkdir("kdrv_osg", NULL);
	if (!osg_proc_dir)
		return -ENOMEM;
	if (!proc_create_single("version", 0444, osg_proc_dir, osg_version_show) ||
	    !proc_create_single("info", 0444, osg_proc_dir, osg_info_show) ||
	    !proc_create_single("help", 0444, osg_proc_dir, osg_help_show) ||
	    !proc_create("cmd", 0644, osg_proc_dir, &osg_cmd_ops) ||
	    !proc_create("dbg_level", 0644, osg_proc_dir, &osg_dbg_level_ops)) {
		proc_remove(osg_proc_dir);
		return -ENOMEM;
	}
	return 0;
}

/* ---- /dev/kdrv_osg: kept for the node; the vendor's ioctl does nothing ---- */

static long osg_misc_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	return 0;
}

static const struct file_operations osg_misc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = osg_misc_ioctl,
	/* laid out alike in both widths */
	NVT_COMPAT_PTR_IOCTL
};

static struct miscdevice osg_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kdrv_osg",
	.fops = &osg_misc_fops,
};

/* ---- platform driver ---- */

static int osg_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct osg_eng *e;
	unsigned long flags;
	u32 id = 0;
	int ret;

	of_property_read_u32(dev->of_node, "device-id", &id);
	if (id >= OSG_MAX_ENG) {
		dev_err(dev, "device-id %u out of range\n", id);
		return -EINVAL;
	}
	e = devm_kzalloc(dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = dev;
	e->id = id;
	spin_lock_init(&e->lock);
	INIT_LIST_HEAD(&e->queue);
	INIT_LIST_HEAD(&e->done);
	INIT_WORK(&e->done_work, osg_done_work);
	mutex_init(&e->cb_lock);
	timer_setup(&e->timer, osg_timeout, 0);
	e->ll_mode = fire_mode != 0;
	e->glb_base = osg_glb_init(e->ll_mode, OSG_INT_MODE);

	e->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(e->base))
		return PTR_ERR(e->base);
	e->irq = platform_get_irq(pdev, 0);
	if (e->irq < 0)
		return e->irq;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	e->ll = dmam_alloc_coherent(dev, OSG_LL_BUF_SIZE, &e->ll_pa, GFP_KERNEL);
	if (!e->ll)
		return -ENOMEM;

	/* the vendor asks for the clock by device name ("f0300000.osg") */
	e->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(e->clk))
		e->clk = devm_clk_get(dev, dev_name(dev));
	if (IS_ERR(e->clk)) {
		dev_warn(dev, "no clock, assuming it is on\n");
		e->clk = NULL;
		e->clk_on = true;
	} else {
		ret = clk_prepare(e->clk);
		if (ret)
			return ret;
	}

	spin_lock_irqsave(&e->lock, flags);
	osg_clk_on(e);
	osg_hw_init(e);
	dev_info(dev, "OSG engine %u: version 0x%08x, %s, irq %d\n", id,
		 osg_rd(e, OSG_VERSION), e->ll_mode ? "link list" : "single fire", e->irq);
	osg_clk_idle(e);
	spin_unlock_irqrestore(&e->lock, flags);

	snprintf(e->irq_name, sizeof(e->irq_name), "osg_chip%u", id);
	ret = devm_request_threaded_irq(dev, e->irq, osg_isr, osg_thread, 0, e->irq_name, e);
	if (ret)
		goto err_clk;

	spin_lock_irqsave(&engines_lock, flags);
	if (engines[id]) {
		spin_unlock_irqrestore(&engines_lock, flags);
		dev_err(dev, "engine %u already registered\n", id);
		ret = -EBUSY;
		goto err_clk;
	}
	WRITE_ONCE(engines[id], e);
	spin_unlock_irqrestore(&engines_lock, flags);
	platform_set_drvdata(pdev, e);
	return 0;

err_clk:
	if (e->clk) {
		if (e->clk_on)
			clk_disable(e->clk);
		clk_unprepare(e->clk);
	}
	return ret;
}

static int osg_remove(struct platform_device *pdev)
{
	struct osg_eng *e = platform_get_drvdata(pdev);
	struct osg_drv_job_cfg *c;
	struct osg_ctx *x, *t;
	unsigned long flags;

	spin_lock_irqsave(&engines_lock, flags);
	WRITE_ONCE(engines[e->id], NULL);
	spin_unlock_irqrestore(&engines_lock, flags);
	devm_free_irq(&pdev->dev, e->irq, e);
	del_timer_sync(&e->timer);

	/* fail what is still queued (a client should not unload us with jobs out) */
	spin_lock_irqsave(&e->lock, flags);
	list_for_each_entry_safe(x, t, &e->queue, node) {
		list_for_each_entry(c, &x->head->job_list_root, list)
			if (c->sts != OSG_DRV_STS_DONE)
				c->sts = OSG_DRV_STS_ERROR;
		list_move_tail(&x->node, &e->done);
	}
	e->ctx = NULL;
	if (e->running) {
		osg_hw_reset(e);
		e->running = false;
	}
	if (OSG_DISABLE_AT_REMOVE) {
		osg_clk_on(e);
		osg_wr(e, OSG_GLB, osg_rd(e, OSG_GLB) & ~OSG_GLB_EN);
		osg_clk_idle(e);
	}
	spin_unlock_irqrestore(&e->lock, flags);
	cancel_work_sync(&e->done_work);
	osg_run_callbacks(e);

	if (e->clk) {
		if (e->clk_on)
			clk_disable(e->clk);
		clk_unprepare(e->clk);
	}
	return 0;
}

static const struct of_device_id osg_of_match[] = {
	{ .compatible = "nvt,nvt_osg" },
	{ }
};
MODULE_DEVICE_TABLE(of, osg_of_match);

static struct platform_driver osg_driver = {
	.probe = osg_probe,
	.remove = osg_remove,
	.driver = {
		.name = "kdrv_osg",
		.of_match_table = osg_of_match,
	},
};

/*
 * layout of the interface structures in this build (include/kdrv_videoosg):
 * kflow_osg's and ours only. The pointer-free fields are the vendor
 * AArch32 offsets in both widths; the list links and the callback, and so
 * the sizes, only in AArch32 (in AArch64 they are wider, and nothing but
 * our own kflow_osg uses them).
 */
#ifndef OSG_DRV_NO_DDR_ID	/* NA51068's are asserted in its osg_main.c */
static_assert(offsetof(struct osg_drv_job_cfg, dst_img.addr) == 0x04);
static_assert(offsetof(struct osg_drv_job_cfg, dst_img.fmt) == 0x10);
static_assert(offsetof(struct osg_drv_job_cfg, graph.img_addr) == 0x14);
static_assert(offsetof(struct osg_drv_job_cfg, graph.img_w) == 0x20);
static_assert(offsetof(struct osg_drv_job_cfg, graph.rot_ddr_id) == 0x34);
static_assert(offsetof(struct osg_drv_job_cfg, graph.color_key_en) == 0x40);
static_assert(offsetof(struct osg_drv_job_cfg, graph.color_key) == 0x42);
static_assert(offsetof(struct osg_drv_job_cfg, graph.pal_tab) == 0x46);
static_assert(offsetof(struct osg_drv_job_cfg, mask.hollow_bd_size) == 0x20);
static_assert(offsetof(struct osg_drv_job_cfg, mask.y0) == 0x24);
static_assert(offsetof(struct osg_drv_job_cfg, mask.fg_alpha) == 0x28);
static_assert(offsetof(struct osg_drv_job_cfg, mosaic.block_size) == 0x20);
static_assert(offsetof(struct osg_drv_job_cfg, sts) == 0x88);
static_assert(offsetof(struct osg_drv_job_head, num) == 0x08);
static_assert(offsetof(struct osg_drv_job_head, id) == 0x0c);
static_assert(offsetof(struct osg_drv_job_head, job_list_root) == 0x10);
#if !NVT_ABI_64
static_assert(offsetof(struct osg_drv_job_cfg, list) == 0x8c);
static_assert(sizeof(struct osg_drv_job_cfg) == 0x94);
static_assert(offsetof(struct osg_drv_job_head, callback) == 0x18);
static_assert(sizeof(struct osg_drv_job_head) == 0x1c);
#endif
#endif

static int __init osg_module_init(void)
{
	int ret;

	if (!mod_init)
		pr_info("kdrv_osg: mod_init=0 ignored, the driver always initialises\n");
	ret = osg_kdrv_init();
	if (ret)
		return ret;
	ret = platform_driver_register(&osg_driver);
	if (ret)
		goto err_kdrv;
	ret = misc_register(&osg_misc);
	if (ret)
		goto err_drv;
	ret = osg_proc_init();
	if (ret)
		goto err_misc;
	pr_info("kdrv_osg: version %s, %d engine(s)\n", OSG_VERSION_STR, osg_engine_count());
	return 0;

err_misc:
	misc_deregister(&osg_misc);
err_drv:
	platform_driver_unregister(&osg_driver);
err_kdrv:
	osg_kdrv_exit();
	return ret;
}

static void __exit osg_module_exit(void)
{
	proc_remove(osg_proc_dir);
	misc_deregister(&osg_misc);
	platform_driver_unregister(&osg_driver);
	osg_kdrv_exit();
}

module_init(osg_module_init);
module_exit(osg_module_exit);

MODULE_DESCRIPTION("NA51103 OSG engine (open kdrv_osg)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION(OSG_VERSION_STR);
