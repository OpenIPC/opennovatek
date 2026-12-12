// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_vpe: driver for the NA51103 VPE (vpe@f0410000, "nvt,vpe"),
 * the scaler of the HDAL video graph, for open_kflow_vpe.
 *
 * Jobs come in groups (struct vpe_drv_job_head, vpe_drv_ctl_put_job()).
 * Each job is turned into link list commands in DMA-coherent memory; the
 * jobs of a group go in one list, up to VPE_BATCH of them, each job's end
 * a NEXT to the following one (the engine runs a job at each NEXT and at
 * the END), as the vendor chains the windows of a display frame. The list
 * is fired (CTRL bit 31); its end interrupt completes its jobs and a
 * tasklet fires the next list, then calls the group's callback
 * once all its jobs are done. A list the engine does not finish within
 * VPE_JOB_TIMEOUT fails and the engine moves on.
 *
 * Device node /dev/kdrv_vpe (no commands, as the vendor's), /proc/kdrv_vpe
 * (cmd, utilization, gating_en). Register map: docs/vpe.md.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/prandom.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <nvt_compat.h>
#include "vpe_drv_logic.h"

#define VPE_DRV_VERSION		"1.00.02-open"

static short vpe_drv_max_job_queue_num = 20;
module_param(vpe_drv_max_job_queue_num, short, 0444);
MODULE_PARM_DESC(vpe_drv_max_job_queue_num, "max job queue num");

static int mod_init = 1;
module_param(mod_init, int, 0444);
MODULE_PARM_DESC(mod_init, "module init");

static int vpe_drv_dbg;
module_param_named(dbg, vpe_drv_dbg, int, 0644);
MODULE_PARM_DESC(dbg, "1: log every job");

#define vpe_err(fmt, ...)	pr_err("kdrv_vpe: %s: " fmt, __func__, ##__VA_ARGS__)
#define vpe_dbg(fmt, ...) do { \
	if (vpe_drv_dbg) \
		pr_info("kdrv_vpe: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

#define VPE_JOB_TIMEOUT		msecs_to_jiffies(1000)
/*
 * Jobs per list: a display frame's windows (the 64-bit NBD App: 6) in one
 * list, one interrupt and one thread wakeup instead of one per window
 */
#define VPE_BATCH		8
#define VPE_LL_TOTAL		(2 * VPE_LL_ENTRIES)	/* the first job always fits */
#define VPE_LL_BUF_SIZE		(VPE_LL_TOTAL * 8)
#define VPE_LOG_NUM		256

struct vpe_log_ent {
	unsigned long t;
	unsigned char e[4];
	unsigned int p0, p1;
};

struct vpe_eng {
	struct device *dev;
	void __iomem *base;
	int irq;
	struct clk *clk;
	void __iomem *cg;			/* the clock controller, mapped; NULL: none */
	void __iomem *rst;			/* its word with the engine's reset line */
	u32 rst_bit;

	unsigned int *ll_va;			/* the list of the jobs in the engine */
	dma_addr_t ll_pa;

	spinlock_t lock;			/* everything below */
	struct vpe_drv_job_head *q_head, *q_tail;	/* q_head: the one in progress */
	int q_num;
	bool busy;				/* a list is in the engine */
	unsigned int batch;			/* q_head's jobs in that list, from drv_cur */
	bool done_pending;			/* hard IRQ saw the list end */
	struct tasklet_struct done_tasklet;	/* completes the list (vpe_done) */
	u32 last_sts;
	unsigned int job_id;			/* 4-bit id in the list end */
	struct vpe_prog prog;
	struct vpe_plan plan;
	struct delayed_work timeout;
	struct work_struct cb_work;		/* callbacks of jobs refused in put_job */
	struct vpe_drv_job_head *refused;	/* newest first */
	u64 fire_ns, busy_ns, busy_ns_shown, shown_ns;
	unsigned int put_cnt, done_cnt, err_cnt, timeout_cnt, cb_cnt, jobs_shown;
	unsigned int timeouts_in_row;		/* lists given up on since the last done */
	bool gating_en;

	struct vpe_log_ent log[VPE_LOG_NUM];
	unsigned int log_idx;

	struct proc_dir_entry *proc_dir;
};

static struct vpe_eng *vpe;		/* the one engine */
static DEFINE_SPINLOCK(vpe_log_lock);

static void vpe_wr32(struct vpe_eng *e, u32 off, u32 val)
{
	writel(val, e->base + off);
}

static u32 vpe_rd32(struct vpe_eng *e, u32 off)
{
	return readl(e->base + off);
}

/* ---- the event log (vpe_drv_ctl_log, also used by kflow) ---- */

void vpe_drv_ctl_log(unsigned char e0, unsigned char e1, unsigned char e2, unsigned char e3,
		     unsigned int p0, unsigned int p1)
{
	struct vpe_eng *e = READ_ONCE(vpe);
	struct vpe_log_ent *l;
	unsigned long flags;

	if (!e)
		return;
	spin_lock_irqsave(&vpe_log_lock, flags);
	l = &e->log[e->log_idx++ % VPE_LOG_NUM];
	l->t = jiffies;
	l->e[0] = e0;
	l->e[1] = e1;
	l->e[2] = e2;
	l->e[3] = e3;
	l->p0 = p0;
	l->p1 = p1;
	spin_unlock_irqrestore(&vpe_log_lock, flags);
}
EXPORT_SYMBOL(vpe_drv_ctl_log);

/* ---- engine and queue (e->lock held) ---- */

/*
 * Fires q_head's jobs from drv_cur, as many as fit one list (VPE_BATCH;
 * each job's list ends in a NEXT to the next one's, the last in the END).
 * Returns false if job drv_cur itself was refused; a later job that is
 * refused ends the list before it and fails on its own turn.
 */
static bool vpe_fire(struct vpe_eng *e)
{
	struct vpe_drv_job_head *h = e->q_head;
	unsigned int at = 0, last = 0, k, id;
	char msg[96];
	int n;

	e->batch = 0;
	for (k = h->drv_cur; k < h->num && e->batch < VPE_BATCH; k++) {
		struct vpe_drv_job_cfg *c = &h->job[k];
		const char *why = NULL;

		if (vpe_job_check_plan(c, &e->plan, msg, sizeof(msg)))
			why = msg;
		else if (vpe_job_program(c, &e->plan, &e->prog, prandom_u32()) < 0)
			why = "too many register writes";
		id = (e->job_id + 1) & 0xf;
		n = why ? 0 : vpe_ll_build(&e->prog, id, e->ll_va + 2 * at, VPE_LL_TOTAL - at,
					   e->ll_pa + 8ull * at);
		if (!why && n < 0)
			why = "list too long";
		if (why) {
			if (e->batch)
				break;		/* the list so far goes; this one on its turn */
			vpe_err("head %#x job %u: %s\n", h->id, k, why);
			return false;
		}
		if (e->batch)	/* the previous job's END: on to this one */
			vpe_ll_next(&e->ll_va[2 * last], e->ll_pa + 8ull * at, e->job_id);
		e->job_id = id;
		c->sts = VPE_DRV_STS_PROC;
		last = at + n - 1;
		at = (at + n + 1) & ~1u;	/* the next list 16-byte aligned */
		e->batch++;
	}
	wmb();	/* the list is in memory before the engine reads it */
	vpe_wr32(e, VPE_INT_STS, 0x1f);
	vpe_wr32(e, VPE_INT_EN, VPE_INT_LL_END);
	vpe_wr32(e, VPE_DMA_LL, (u32)e->ll_pa);
	vpe_wr32(e, VPE_DMA_LL_HI, 0);
	e->busy = true;
	e->fire_ns = ktime_get_ns();
	vpe_dbg("head %#x jobs %u..%u: %d columns (last), %u commands at %pad\n", h->id,
		h->drv_cur, h->drv_cur + e->batch - 1, e->plan.n, last + 1, &e->ll_pa);
	vpe_wr32(e, VPE_CTRL, (vpe_rd32(e, VPE_CTRL) & ~(VPE_CTRL_START | 1u)) | VPE_CTRL_LL_FIRE);
	vpe_drv_ctl_log(KDRV_VPE, 1, h->drv_cur, e->batch, h->id, last + 1);
	schedule_delayed_work(&e->timeout, VPE_JOB_TIMEOUT);
	return true;
}

/*
 * Marks the current job with sts and moves on. Returns the head if it is
 * now complete (taken off the queue; the caller runs its callback after
 * dropping the lock), else NULL.
 */
static struct vpe_drv_job_head *vpe_job_end(struct vpe_eng *e, enum vpe_drv_sts sts)
{
	struct vpe_drv_job_head *h = e->q_head;
	struct vpe_drv_job_cfg *c = &h->job[h->drv_cur];

	c->sts = sts;
	if (sts != VPE_DRV_STS_DONE)
		h->sts = sts;
	if (c->flow_cb)
		c->flow_cb(c, h, NULL);
	if (++h->drv_cur < h->num)
		return NULL;
	e->q_head = h->drv_next;
	if (!e->q_head)
		e->q_tail = NULL;
	e->q_num--;
	h->drv_next = NULL;
	return h;
}

/*
 * Starts the next job if the engine is idle; finished heads (refused
 * jobs) are collected on *done for the caller's callbacks.
 */
static void vpe_kick(struct vpe_eng *e, struct vpe_drv_job_head **done)
{
	struct vpe_drv_job_head *h;

	while (!e->busy && e->q_head) {
		if (vpe_fire(e))
			return;
		e->err_cnt++;
		h = vpe_job_end(e, VPE_DRV_STS_ERROR);
		if (h) {
			h->drv_next = *done;
			*done = h;
		}
	}
}

static void vpe_run_callbacks(struct vpe_eng *e, struct vpe_drv_job_head *done)
{
	struct vpe_drv_job_head *next;

	/* collected newest first; call them in completion order */
	struct vpe_drv_job_head *rev = NULL;

	while (done) {
		next = done->drv_next;
		done->drv_next = rev;
		rev = done;
		done = next;
	}
	while (rev) {
		next = rev->drv_next;
		rev->drv_next = NULL;
		e->cb_cnt++;
		vpe_drv_ctl_log(KDRV_VPE, 3, rev->sts, 0, rev->id, 0);
		if (rev->callback)
			rev->callback(rev);
		rev = next;
	}
}

/* the engine finished (or gave up on) the current job */
static void vpe_finish_current(struct vpe_eng *e, enum vpe_drv_sts sts)
{
	struct vpe_drv_job_head *done = NULL, *h;
	unsigned long flags;
	unsigned int i;

	spin_lock_irqsave(&e->lock, flags);
	if (!e->busy || !e->q_head) {
		spin_unlock_irqrestore(&e->lock, flags);
		return;
	}
	e->busy = false;
	e->busy_ns += ktime_get_ns() - e->fire_ns;
	/* every job of the list (all of q_head; the last may complete it) */
	for (i = 0; i < e->batch && e->q_head; i++) {
		if (sts == VPE_DRV_STS_DONE)
			e->done_cnt++;
		else
			e->err_cnt++;
		h = vpe_job_end(e, sts);
		if (h) {
			h->drv_next = done;
			done = h;
			break;
		}
	}
	e->batch = 0;
	vpe_kick(e, &done);
	spin_unlock_irqrestore(&e->lock, flags);
	vpe_run_callbacks(e, done);
}

static irqreturn_t vpe_isr(int irq, void *data)
{
	struct vpe_eng *e = data;
	u32 sts;

	sts = vpe_rd32(e, VPE_INT_STS) & vpe_rd32(e, VPE_INT_EN);
	if (!sts)
		return IRQ_NONE;
	vpe_wr32(e, VPE_INT_STS, sts);
	if (sts & VPE_INT_LL_ERR)
		vpe_err("link list error\n");
	if (sts & VPE_INT_DMA0_ERR)
		vpe_err("dma0 error\n");
	if (sts & VPE_INT_DMA1_ERR)
		vpe_err("dma1 error\n");
	spin_lock(&e->lock);
	e->last_sts = sts;
	if (sts & (VPE_INT_LL_END | VPE_INT_FRAME_END))
		e->done_pending = true;
	spin_unlock(&e->lock);
	tasklet_schedule(&e->done_tasklet);
	return IRQ_HANDLED;
}

/*
 * The list's end, in a tasklet scheduled by the hard IRQ (as the vendor's
 * kdrv_vpe): the jobs complete, the next list starts and the callbacks run
 * (em completes VPE jobs in its own tasklet, gs puts the next ones). None
 * of it sleeps; an interrupt thread cost a thread wake-up per list.
 */
static void vpe_done(struct tasklet_struct *t)
{
	struct vpe_eng *e = from_tasklet(e, t, done_tasklet);
	unsigned long flags;
	bool done;
	u32 sts;

	spin_lock_irqsave(&e->lock, flags);
	done = e->done_pending;
	sts = e->last_sts;
	e->done_pending = false;
	/* a list that ended while still the engine's: the stall streak is over
	 * (one the timeout already took keeps its count) */
	if (done && e->busy)
		e->timeouts_in_row = 0;
	spin_unlock_irqrestore(&e->lock, flags);
	if (!done)
		return;
	cancel_delayed_work(&e->timeout);
	vpe_finish_current(e, (sts & (VPE_INT_LL_ERR | VPE_INT_DMA0_ERR | VPE_INT_DMA1_ERR)) ?
			   VPE_DRV_STS_ERROR : VPE_DRV_STS_DONE);
}

/*
 * A list that never ends leaves the engine stalled for every later one
 * (NT98332: no interrupt, status 0, until reset). Under e->lock: the
 * engine's own reset (CTRL [0]); the second list in a row given up on
 * also pulses its reset line in the clock controller, which brought a
 * stalled engine back on the board when [0] alone did not. The clock
 * driver resets it only when the clock is first prepared, and keeps it
 * prepared itself, so the word is written here (a read-modify-write
 * outside the clock driver's lock: the word is shared with other
 * engines' resets, which their drivers touch at probe only).
 */
static void vpe_hw_reset(struct vpe_eng *e, bool line)
{
	u32 ctrl = vpe_rd32(e, VPE_CTRL) & ~(VPE_CTRL_LL_FIRE | VPE_CTRL_START);

	vpe_wr32(e, VPE_CTRL, ctrl | 1u);
	udelay(10);
	vpe_wr32(e, VPE_CTRL, ctrl & ~1u);
	if (line && e->rst) {
		u32 v = readl(e->rst);

		writel(v & ~BIT(e->rst_bit), e->rst);
		udelay(10);
		writel(v | BIT(e->rst_bit), e->rst);
		udelay(10);
	}
	vpe_wr32(e, VPE_INT_EN, 0);
	vpe_wr32(e, VPE_INT_STS, 0x1f);
}

static void vpe_timeout_work(struct work_struct *w)
{
	struct vpe_eng *e = container_of(to_delayed_work(w), struct vpe_eng, timeout);
	unsigned long flags;
	bool busy;

	spin_lock_irqsave(&e->lock, flags);
	busy = e->busy;
	if (busy) {
		e->timeout_cnt++;
		vpe_err("job of head %#x: no interrupt in %u ms (sts %#x), dropped\n",
			e->q_head ? e->q_head->id : 0, jiffies_to_msecs(VPE_JOB_TIMEOUT),
			vpe_rd32(e, VPE_INT_STS));
		vpe_hw_reset(e, ++e->timeouts_in_row > 1);
	}
	spin_unlock_irqrestore(&e->lock, flags);
	if (busy)
		vpe_finish_current(e, VPE_DRV_STS_ERROR);
}

static void vpe_cb_work(struct work_struct *w)
{
	struct vpe_eng *e = container_of(w, struct vpe_eng, cb_work);
	struct vpe_drv_job_head *done;
	unsigned long flags;

	spin_lock_irqsave(&e->lock, flags);
	done = e->refused;
	e->refused = NULL;
	spin_unlock_irqrestore(&e->lock, flags);
	vpe_run_callbacks(e, done);
}

/* ---- exports ---- */

enum vpe_drv_sts vpe_drv_ctl_put_job(struct vpe_drv_job_head *head)
{
	struct vpe_eng *e = READ_ONCE(vpe);
	struct vpe_drv_job_head *done = NULL;
	unsigned long flags;
	int i;

	if (!head || !head->num || !head->job || !head->callback) {
		vpe_err("bad head %p\n", head);
		return VPE_DRV_STS_ERROR;
	}
	if (!e || !mod_init) {
		vpe_err("no engine\n");
		return VPE_DRV_STS_ERROR;
	}
	if (head->chip >= (unsigned int)vpe_drv_eng_get_chip_num() ||
	    head->eng >= (unsigned int)vpe_drv_eng_get_eng_num()) {
		vpe_err("parameter error chip:%u eng:%u\n", head->chip, head->eng);
		return VPE_DRV_STS_ERROR;
	}
	spin_lock_irqsave(&e->lock, flags);
	if (e->q_num >= vpe_drv_max_job_queue_num) {
		spin_unlock_irqrestore(&e->lock, flags);
		return VPE_DRV_STS_QFULL;
	}
	head->sts = VPE_DRV_STS_DONE;
	head->drv_cur = 0;
	head->drv_next = NULL;
	head->drv_put_time = jiffies;
	for (i = 0; i < head->num; i++)
		head->job[i].sts = VPE_DRV_STS_QUEUE;
	if (e->q_tail)
		e->q_tail->drv_next = head;
	else
		e->q_head = head;
	e->q_tail = head;
	e->q_num++;
	e->put_cnt++;
	vpe_drv_ctl_log(KDRV_VPE, 0, head->num, 0, head->id, 0);
	vpe_kick(e, &done);
	/* refused jobs: their callbacks run from a work item, not in the caller's context */
	if (done) {
		struct vpe_drv_job_head *last = done;

		while (last->drv_next)
			last = last->drv_next;
		last->drv_next = e->refused;
		e->refused = done;
		schedule_work(&e->cb_work);
	}
	spin_unlock_irqrestore(&e->lock, flags);
	return VPE_DRV_STS_OK;
}
EXPORT_SYMBOL(vpe_drv_ctl_put_job);

int vpe_drv_ctl_chk_col(struct vpe_drv_job_cfg *job_cfg)
{
	static struct vpe_plan plan;	/* under vpe_chk_lock: too big for the stack */
	static DEFINE_SPINLOCK(vpe_chk_lock);
	unsigned long flags;
	char msg[96];
	int n;

	if (!job_cfg)
		return -1;
	spin_lock_irqsave(&vpe_chk_lock, flags);
	n = vpe_job_check_plan(job_cfg, &plan, msg, sizeof(msg)) ? -1 : plan.n;
	spin_unlock_irqrestore(&vpe_chk_lock, flags);
	if (n < 0)
		vpe_err("%s\n", msg);
	return n;
}
EXPORT_SYMBOL(vpe_drv_ctl_chk_col);

int vpe_drv_eng_get_chip_num(void)
{
	return 1;
}
EXPORT_SYMBOL(vpe_drv_eng_get_chip_num);

int vpe_drv_eng_get_eng_num(void)
{
	return 1;
}
EXPORT_SYMBOL(vpe_drv_eng_get_eng_num);

const struct vpe_drv_src_align_info *vpe_drv_sca_get_src_align_tab(int *tab_num)
{
	if (tab_num)
		*tab_num = VPE_ARRAY_SIZE(vpe_src_align_tab);
	return vpe_src_align_tab;
}
EXPORT_SYMBOL(vpe_drv_sca_get_src_align_tab);

const struct vpe_drv_dst_align_info *vpe_drv_sca_get_dst_align_tab(int *tab_num)
{
	if (tab_num)
		*tab_num = VPE_ARRAY_SIZE(vpe_dst_align_tab);
	return vpe_dst_align_tab;
}
EXPORT_SYMBOL(vpe_drv_sca_get_dst_align_tab);

/* drops every queued job (unload) */
static void vpe_flush(struct vpe_eng *e)
{
	struct vpe_drv_job_head *done = NULL, *h;
	unsigned long flags;

	cancel_delayed_work_sync(&e->timeout);
	flush_work(&e->cb_work);
	spin_lock_irqsave(&e->lock, flags);
	if (e->busy) {
		vpe_wr32(e, VPE_CTRL, vpe_rd32(e, VPE_CTRL) & ~(VPE_CTRL_LL_FIRE | VPE_CTRL_START));
		e->busy = false;
	}
	e->batch = 0;
	while (e->q_head) {
		h = vpe_job_end(e, VPE_DRV_STS_FLUSH);
		if (h) {
			h->drv_next = done;
			done = h;
		}
	}
	spin_unlock_irqrestore(&e->lock, flags);
	vpe_run_callbacks(e, done);
}

/* ---- /proc/kdrv_vpe ---- */

static int vpe_cmd_show(struct seq_file *m, void *v)
{
	struct vpe_eng *e = m->private;
	unsigned long flags;

	seq_puts(m, "read cmd: echo [cmd] > cmd\n");
	seq_puts(m, "  ver        driver version\n");
	seq_puts(m, "  dump_info  engine and queue state (kernel log)\n");
	seq_puts(m, "  log        the event log (kernel log)\n");
	seq_puts(m, "  dbg <0|1>  log every job\n");
	spin_lock_irqsave(&e->lock, flags);
	seq_printf(m, "queue %d/%d busy %d put %u done %u err %u timeout %u cb %u\n",
		   e->q_num, vpe_drv_max_job_queue_num, e->busy, e->put_cnt, e->done_cnt,
		   e->err_cnt, e->timeout_cnt, e->cb_cnt);
	spin_unlock_irqrestore(&e->lock, flags);
	return 0;
}

static int vpe_cmd_open(struct inode *inode, struct file *file)
{
	return single_open(file, vpe_cmd_show, PDE_DATA(inode));
}

static void vpe_dump_info(struct vpe_eng *e)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&e->lock, flags);
	pr_info("kdrv_vpe: queue %d/%d busy %d sts %#x en %#x ctrl %#x ll %#x\n", e->q_num,
		vpe_drv_max_job_queue_num, e->busy, vpe_rd32(e, VPE_INT_STS),
		vpe_rd32(e, VPE_INT_EN), vpe_rd32(e, VPE_CTRL), vpe_rd32(e, VPE_DMA_LL));
	for (i = 0; i < 0x20; i += 4)
		pr_info("kdrv_vpe: %03x: %08x\n", i, vpe_rd32(e, i));
	spin_unlock_irqrestore(&e->lock, flags);
}

static void vpe_dump_log(struct vpe_eng *e)
{
	unsigned long flags;
	unsigned int i, n;

	spin_lock_irqsave(&vpe_log_lock, flags);
	n = min_t(unsigned int, e->log_idx, VPE_LOG_NUM);
	if (!n)
		pr_info("kdrv_vpe: log empty\n");
	for (i = e->log_idx - n; i != e->log_idx; i++) {
		struct vpe_log_ent *l = &e->log[i % VPE_LOG_NUM];

		pr_info("kdrv_vpe: %lu %.2x %.2x %.2x %.2x %u %u\n", l->t, l->e[0], l->e[1],
			l->e[2], l->e[3], l->p0, l->p1);
	}
	spin_unlock_irqrestore(&vpe_log_lock, flags);
}

static ssize_t vpe_cmd_write(struct file *file, const char __user *buf, size_t len, loff_t *pos)
{
	struct vpe_eng *e = PDE_DATA(file_inode(file));
	char cmd[32];
	int v;

	if (!len || len >= sizeof(cmd))
		return -EINVAL;
	if (copy_from_user(cmd, buf, len))
		return -EFAULT;
	cmd[len] = 0;
	strim(cmd);
	if (!strcmp(cmd, "ver"))
		pr_info("kdrv_vpe version %s\n", VPE_DRV_VERSION);
	else if (!strcmp(cmd, "dump_info"))
		vpe_dump_info(e);
	else if (!strcmp(cmd, "log"))
		vpe_dump_log(e);
	else if (sscanf(cmd, "dbg %d", &v) == 1)
		vpe_drv_dbg = v;
	else
		return -EINVAL;
	return len;
}

static const struct proc_ops vpe_cmd_ops = {
	.proc_open = vpe_cmd_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = vpe_cmd_write,
};

/* usage (busy %) and jobs a second since the last read */
static int vpe_util_show(struct seq_file *m, void *v)
{
	struct vpe_eng *e = m->private;
	unsigned long flags;
	u64 now = ktime_get_ns(), span, busy;
	unsigned int jobs;

	spin_lock_irqsave(&e->lock, flags);
	span = now - e->shown_ns;
	busy = e->busy_ns - e->busy_ns_shown;
	jobs = e->done_cnt + e->err_cnt - e->jobs_shown;
	e->shown_ns = now;
	e->busy_ns_shown = e->busy_ns;
	e->jobs_shown = e->done_cnt + e->err_cnt;
	spin_unlock_irqrestore(&e->lock, flags);
	seq_puts(m, "chip eng usage    fps\n");
	seq_printf(m, "%4d %3d %5llu %6llu\n", 0, 0, span ? div64_u64(busy * 100, span) : 0,
		   span ? div64_u64((u64)jobs * NSEC_PER_SEC, span) : 0);
	return 0;
}

static int vpe_util_open(struct inode *inode, struct file *file)
{
	return single_open(file, vpe_util_show, PDE_DATA(inode));
}

static const struct proc_ops vpe_util_ops = {
	.proc_open = vpe_util_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int vpe_gating_show(struct seq_file *m, void *v)
{
	struct vpe_eng *e = m->private;

	seq_puts(m, "command: echo <1:enable, 0:disable>\n");
	seq_printf(m, "gating en = %d\n", e->gating_en);
	return 0;
}

static int vpe_gating_open(struct inode *inode, struct file *file)
{
	return single_open(file, vpe_gating_show, PDE_DATA(inode));
}

static ssize_t vpe_gating_write(struct file *file, const char __user *buf, size_t len,
				loff_t *pos)
{
	struct vpe_eng *e = PDE_DATA(file_inode(file));
	int v;

	if (kstrtoint_from_user(buf, len, 0, &v))
		return -EINVAL;
	e->gating_en = !!v;	/* accepted; the clock stays on (see README) */
	return len;
}

static const struct proc_ops vpe_gating_ops = {
	.proc_open = vpe_gating_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = vpe_gating_write,
};

/* ---- /dev/kdrv_vpe: the vendor's has no commands ---- */

static long vpe_misc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return 0;
}

static const struct file_operations vpe_misc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = vpe_misc_ioctl,
	NVT_COMPAT_PTR_IOCTL	/* no commands: AArch32 callers alike */
};

static struct miscdevice vpe_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kdrv_vpe",
	.fops = &vpe_misc_fops,
};

/* ---- platform driver ---- */

/*
 * The engine's reset line: the clock node's reset_reg_offset /
 * reset_bit_idx in the clock controller ("nvt,core_clk"), as Novatek's
 * device trees describe each engine clock. Without them only the
 * engine's own reset is used.
 */
static void vpe_map_reset(struct vpe_eng *e)
{
	struct device_node *ck, *cg;
	struct resource r;
	u32 off, bit;
	void __iomem *base;

	ck = of_parse_phandle(e->dev->of_node, "clocks", 0);
	if (!ck)
		return;
	if (of_property_read_u32(ck, "reset_reg_offset", &off) ||
	    of_property_read_u32(ck, "reset_bit_idx", &bit) || !off || bit > 31) {
		of_node_put(ck);
		return;
	}
	of_node_put(ck);
	cg = of_find_compatible_node(NULL, NULL, "nvt,core_clk");
	if (!cg)
		return;
	/* the word inside the controller's region, or no reset line */
	if (of_address_to_resource(cg, 0, &r) || (off & 3) || off + 4 > resource_size(&r)) {
		dev_warn(e->dev, "reset word 0x%x outside the clock controller: not used\n", off);
		of_node_put(cg);
		return;
	}
	base = of_iomap(cg, 0);	/* the clock driver's region: not requested again */
	of_node_put(cg);
	if (!base)
		return;
	e->cg = base;
	e->rst = base + off;
	e->rst_bit = bit;
}

static int vpe_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct vpe_eng *e;
	struct resource *res;
	int ret;

	if (vpe) {
		dev_err(dev, "only one VPE is supported\n");
		return -EBUSY;
	}
	e = devm_kzalloc(dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = dev;
	spin_lock_init(&e->lock);
	INIT_DELAYED_WORK(&e->timeout, vpe_timeout_work);
	INIT_WORK(&e->cb_work, vpe_cb_work);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	e->base = devm_ioremap_resource(dev, res);
	if (IS_ERR(e->base))
		return PTR_ERR(e->base);
	e->irq = platform_get_irq(pdev, 0);
	if (e->irq < 0)
		return e->irq;

	e->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(e->clk)) {
		dev_warn(dev, "no clock (%ld), running without\n", PTR_ERR(e->clk));
		e->clk = NULL;
	} else {
		ret = clk_prepare_enable(e->clk);
		if (ret) {
			dev_warn(dev, "clock enable failed (%d)\n", ret);
			e->clk = NULL;
		}
	}

	vpe_map_reset(e);

	ret = dma_set_coherent_mask(dev, DMA_BIT_MASK(32));
	if (ret)
		goto err_clk;
	e->ll_va = dma_alloc_coherent(dev, VPE_LL_BUF_SIZE, &e->ll_pa, GFP_KERNEL);
	if (!e->ll_va) {
		ret = -ENOMEM;
		goto err_clk;
	}

	/* quiet engine: no interrupts until a job enables them */
	vpe_wr32(e, VPE_INT_EN, 0);
	vpe_wr32(e, VPE_INT_STS, 0x1f);

	tasklet_setup(&e->done_tasklet, vpe_done);
	ret = devm_request_irq(dev, e->irq, vpe_isr, 0, "kdrv_vpe", e);
	if (ret) {
		dev_err(dev, "irq %d: %d\n", e->irq, ret);
		goto err_dma;
	}

	e->shown_ns = ktime_get_ns();
	e->proc_dir = proc_mkdir("kdrv_vpe", NULL);
	if (e->proc_dir) {
		proc_create_data("cmd", 0644, e->proc_dir, &vpe_cmd_ops, e);
		proc_create_data("utilization", 0444, e->proc_dir, &vpe_util_ops, e);
		proc_create_data("gating_en", 0644, e->proc_dir, &vpe_gating_ops, e);
	}
	platform_set_drvdata(pdev, e);
	WRITE_ONCE(vpe, e);
	dev_info(dev, "VPE at %pa, irq %d, list buffer %pad, reset line %s\n", &res->start, e->irq,
		 &e->ll_pa, e->rst ? "found" : "not found");
	return 0;

err_dma:
	dma_free_coherent(dev, VPE_LL_BUF_SIZE, e->ll_va, e->ll_pa);
err_clk:
	if (e->cg)
		iounmap(e->cg);
	if (e->clk)
		clk_disable_unprepare(e->clk);
	return ret;
}

static int vpe_remove(struct platform_device *pdev)
{
	struct vpe_eng *e = platform_get_drvdata(pdev);

	vpe_flush(e);
	WRITE_ONCE(vpe, NULL);
	vpe_wr32(e, VPE_INT_EN, 0);
	vpe_wr32(e, VPE_INT_STS, 0x1f);
	devm_free_irq(e->dev, e->irq, e);
	tasklet_kill(&e->done_tasklet);
	if (e->proc_dir)
		proc_remove(e->proc_dir);
	dma_free_coherent(e->dev, VPE_LL_BUF_SIZE, e->ll_va, e->ll_pa);
	if (e->cg)
		iounmap(e->cg);
	if (e->clk)
		clk_disable_unprepare(e->clk);
	return 0;
}

static const struct of_device_id vpe_of_match[] = {
	{ .compatible = "nvt,vpe" },
	{ }
};
MODULE_DEVICE_TABLE(of, vpe_of_match);

static struct platform_driver vpe_driver = {
	.probe = vpe_probe,
	.remove = vpe_remove,
	.driver = {
		.name = "kdrv_vpe",
		.of_match_table = vpe_of_match,
	},
};

static int __init vpe_drv_init(void)
{
	int ret;

	pr_info("kdrv_vpe version %s\n", VPE_DRV_VERSION);
	if (vpe_drv_max_job_queue_num < 1)
		vpe_drv_max_job_queue_num = 1;
	ret = platform_driver_register(&vpe_driver);
	if (ret)
		return ret;
	ret = misc_register(&vpe_misc);
	if (ret) {
		platform_driver_unregister(&vpe_driver);
		return ret;
	}
	return 0;
}

static void __exit vpe_drv_exit(void)
{
	misc_deregister(&vpe_misc);
	platform_driver_unregister(&vpe_driver);
}

module_init(vpe_drv_init);
module_exit(vpe_drv_exit);

MODULE_AUTHOR("OpenIPC");
MODULE_DESCRIPTION("NA51103 VPE (scaler) driver, open replacement of kdrv_vpe.ko");
MODULE_LICENSE("GPL");
MODULE_VERSION(VPE_DRV_VERSION);
