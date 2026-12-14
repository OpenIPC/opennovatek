// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_ai: the NA51103 / NA51068 AI engines (CNN, NUE, NUE2)
 * running link lists. Each engine takes one list at a time from a FIFO of jobs; its
 * list-end interrupt completes the job and starts the next; a job past
 * its timeout resets the engine and fails.
 *
 * The engine sequences follow Novatek's GPL kdrv_ai of the NT9856x SDK
 * (rtos/code/hdal/vendor/ai/drivers/k_driver/source/kdrv_ai: cnn_lib.c
 * cnn_ll_setmode() / cnn_ll_isr_start() / cnn_ll_pause() / cnn_reset() /
 * cnn_isr(), and the nue_lib.c / nue2_lib.c ones; Copyright Novatek
 * Microelectronics Corp., distributed with the GPL kdrv_ai module),
 * rewritten for Linux and each SoC's register layout (kdrv_ai_regs.h):
 *
 *   start:  interrupts off, status cleared; list address (and NA51103's
 *           base and bits 35:32); list interrupts on; control LL_FIRE
 *           (NA51068's CNN: CNN_SRAMCTRL cleared with it)
 *   done:   status & enable, written back; list end -> 0, list error ->
 *           -EIO; LL_FIRE and LL_TERMINATE cleared (cnn_ll_pause)
 *   reset:  DMA disable, wait for idle, software reset pulse, DMA enable
 *           (cnn_reset), interrupts off and status cleared; with the lock
 *           dropped (the idle wait can take 10 ms), the engine marked
 *           resetting so that nothing starts on it meanwhile
 *
 * Clocks and SRAM as the vendor's kdrv_ai: each engine's clock from the
 * board tree, named after its window ("f0400000.ai" for the CNN, ... on
 * AArch32, "2f0400000.ai" on AArch64; NA51068's "fec40000.ai" ...) on
 * KAI_CLK_PLL (NA51103's PLL8, NA51068's PLL2) and its SRAM out of
 * shutdown (nvt_disable_sram_shutdown) while the module is loaded. The
 * clock's prepare is also the engine's reset release (the clock
 * driver's). On NA51103 the CNN's working SRAM sits behind a mux, the clock
 * "cnn_shared_sram", that the kernel leaves on "cnn_sram_cpu": the CPU's.
 * The vendor's cnn_init moves it to "cnn_sram_cnn" (cnn_pt_sram_switch).
 * Without that the CNN still runs its lists, but with SRAM it does not
 * own, so what it computes is wrong and differs from run to run: a CNN
 * that cannot have it is left out; unloaded, the mux goes back.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <linux/completion.h>
#include <kdrv_ai/kdrv_ai.h>
#include "kdrv_ai_regs.h"
#include "kdrv_ai_int.h"

static unsigned int kdrv_ai_timeout_ms = 2000;
module_param_named(timeout_ms, kdrv_ai_timeout_ms, uint, 0644);
MODULE_PARM_DESC(timeout_ms, "a link list's default timeout (ms)");

extern void nvt_disable_sram_shutdown(int id);
extern void nvt_enable_sram_shutdown(int id);

struct kai_eng kai_engs[3];

static inline u32 kai_rd(struct kai_eng *e, unsigned int off)
{
	return readl(e->base + off);
}

static inline void kai_wr(struct kai_eng *e, unsigned int off, u32 v)
{
	writel(v, e->base + off);
}

/* an engine set up (its interrupt too) and not being taken down */
static struct kai_eng *kai_eng_of(enum kdrv_ai_eng eng)
{
	if (eng == KDRV_AI_ENG_CNN2)
		eng = KDRV_AI_ENG_CNN;
	if ((unsigned int)eng >= ARRAY_SIZE(kai_engs) || !READ_ONCE(kai_engs[eng].ready))
		return NULL;
	return &kai_engs[eng];
}

bool kdrv_ai_eng_present(enum kdrv_ai_eng eng)
{
	return kai_eng_of(eng) != NULL;
}
EXPORT_SYMBOL(kdrv_ai_eng_present);

static unsigned int kai_job_timeout(struct kdrv_ai_job *job)
{
	return job->timeout_ms ? job->timeout_ms : kdrv_ai_timeout_ms;
}

/* the engine stopped: list fire and terminate off (cnn_ll_pause) */
static void kai_hw_stop(struct kai_eng *e)
{
	kai_wr(e, KAI_CTRL, kai_rd(e, KAI_CTRL) & ~(KAI_CTRL_LL_FIRE | KAI_CTRL_START));
	kai_wr(e, e->d->ll_term, kai_rd(e, e->d->ll_term) & ~1u);
}

/* cnn_reset(): idle the DMA, pulse the software reset */
static void kai_hw_reset(struct kai_eng *e)
{
	const struct kai_eng_desc *d = e->d;
	int i;

	kai_wr(e, d->inte, 0);
	kai_wr(e, d->dma, kai_rd(e, d->dma) | 1u);
	for (i = 0; i < 1000; i++) {
		if (kai_rd(e, d->idle) & (1u << d->idle_bit))
			break;
		udelay(10);
	}
	if (i == 1000)
		pr_warn("kdrv_ai: %s: DMA not idle before reset\n", d->name);
	kai_wr(e, KAI_CTRL, KAI_CTRL_SW_RST);
	udelay(1);
	kai_wr(e, KAI_CTRL, 0);
	kai_wr(e, d->dma, kai_rd(e, d->dma) & ~1u);
	kai_wr(e, d->ints, 0xFFFFFFFF);
	e->resets++;
}

/* start the list of e->cur (cnn_ll_setmode + cnn_ll_isr_start); lock held */
static void kai_hw_start(struct kai_eng *e)
{
	const struct kai_eng_desc *d = e->d;
	struct kdrv_ai_job *job = e->cur;

	kai_wr(e, d->inte, 0);
	kai_wr(e, d->ints, 0xFFFFFFFF);
	kai_wr(e, d->ll_addr, lower_32_bits(job->ll_pa) & ~3u);
	if (d->ll_base)
		kai_wr(e, d->ll_base, lower_32_bits(job->ll_base));
	if (d->ll_msb)
		kai_wr(e, d->ll_msb, upper_32_bits(job->ll_pa) & 0xF);
	if (d->ll_base_msb)
		kai_wr(e, d->ll_base_msb, upper_32_bits(job->ll_base) & 0xF);
	kai_wr(e, d->ll_term, kai_rd(e, d->ll_term) & ~1u);
	kai_wr(e, d->inte, KAI_INT_LL);
	e->t_start = ktime_get();
	if (!++e->seq)
		e->seq = 1;
	kai_wr(e, KAI_CTRL, (kai_rd(e, KAI_CTRL) & ~(KAI_CTRL_START | d->fire_clr)) |
	       KAI_CTRL_LL_FIRE);
	mod_delayed_work(system_wq, &e->timeout, msecs_to_jiffies(kai_job_timeout(job)));
}

/* take the next queued job, if the engine is free; lock held */
static void kai_kick(struct kai_eng *e)
{
	if (e->cur || e->resetting || !e->ready || list_empty(&e->queue))
		return;
	e->cur = list_first_entry(&e->queue, struct kdrv_ai_job, node);
	list_del_init(&e->cur->node);
	e->queued--;
	kai_hw_start(e);
}

/* the reset of an engine marked resetting, without the lock; then the next job */
static void kai_reset_unlocked(struct kai_eng *e)
{
	unsigned long flags;

	kai_hw_reset(e);
	spin_lock_irqsave(&e->lock, flags);
	e->resetting = false;
	kai_kick(e);
	spin_unlock_irqrestore(&e->lock, flags);
}

/*
 * The running job ended with status st -- if it is still the one started
 * as seq (0: whichever runs; a late interrupt or timeout must not end the
 * next job) -- done() outside the lock. A job that did not end by itself
 * (st not 0: a broken list, a timeout, cancelled) resets the engine first.
 */
static void kai_finish(struct kai_eng *e, int st, u32 seq)
{
	struct kdrv_ai_job *job;
	unsigned long flags;
	bool reset = st != 0;

	spin_lock_irqsave(&e->lock, flags);
	job = e->cur;
	if (!job || (seq && seq != e->seq)) {
		spin_unlock_irqrestore(&e->lock, flags);
		return;
	}
	cancel_delayed_work(&e->timeout);
	kai_hw_stop(e);
	job->status = st;
	job->run_ns = ktime_to_ns(ktime_sub(ktime_get(), e->t_start));
	e->busy_ns += job->run_ns;
	e->jobs++;
	if (st == -EIO)
		e->errors++;
	else if (st == -ETIMEDOUT)
		e->timeouts++;
	e->cur = NULL;
	if (reset)
		e->resetting = true;
	else
		kai_kick(e);
	spin_unlock_irqrestore(&e->lock, flags);
	if (reset)
		kai_reset_unlocked(e);
	if (job->done)
		job->done(job, st);
}

/*
 * Under the engine's lock: the status read, acknowledged and tied to the
 * job running (seq) in one step, so that a timeout or reset ending that
 * job and starting the next on another CPU cannot come in between.
 */
static irqreturn_t kai_isr(int irq, void *data)
{
	struct kai_eng *e = data;
	irqreturn_t ret = IRQ_HANDLED;
	u32 st;

	spin_lock(&e->lock);
	if (!e->base) {			/* taken down (its interrupts were off) */
		spin_unlock(&e->lock);
		return IRQ_NONE;
	}
	st = kai_rd(e, e->d->ints) & kai_rd(e, e->d->inte);
	if (!st) {
		spin_unlock(&e->lock);
		return IRQ_NONE;
	}
	kai_wr(e, e->d->ints, st);
	e->last_ints = st;
	if ((st & KAI_INT_LL) && e->cur && !e->resetting) {
		kai_wr(e, e->d->inte, 0);
		e->pending_st = st;
		e->irq_seq = e->seq;
		ret = IRQ_WAKE_THREAD;
	}
	spin_unlock(&e->lock);
	return ret;
}

static irqreturn_t kai_thread(int irq, void *data)
{
	struct kai_eng *e = data;
	u32 st = e->pending_st;

	if (st & KAI_INT_LLERROR) {
		pr_err_ratelimited("kdrv_ai: %s: illegal link list\n", e->d->name);
		kai_finish(e, -EIO, e->irq_seq);
	} else {
		kai_finish(e, 0, e->irq_seq);
	}
	return IRQ_HANDLED;
}

static void kai_timeout(struct work_struct *w)
{
	struct kai_eng *e = container_of(to_delayed_work(w), struct kai_eng, timeout);
	unsigned long flags;
	u32 seq = 0;

	/* only the job running past its time: one started since re-armed us */
	spin_lock_irqsave(&e->lock, flags);
	if (e->cur && ktime_ms_delta(ktime_get(), e->t_start) >= kai_job_timeout(e->cur))
		seq = e->seq;
	spin_unlock_irqrestore(&e->lock, flags);
	if (!seq)
		return;
	pr_err_ratelimited("kdrv_ai: %s: link list timed out (status 0x%08x)\n",
			   e->d->name, kai_rd(e, e->d->ints));
	kai_finish(e, -ETIMEDOUT, seq);
}

int kdrv_ai_submit(enum kdrv_ai_eng eng, struct kdrv_ai_job *job)
{
	struct kai_eng *e = kai_eng_of(eng);
	unsigned long flags;

	if (!e)
		return -ENODEV;
	if (!job->ll_pa || (job->ll_pa & 3) || job->ll_pa >= kai_eng_addr_limit(e->d))
		return -EINVAL;
	/* offset updates need a list base register (NA51068 has none) */
	if (job->ll_base && (!e->d->ll_base || job->ll_base >= kai_eng_addr_limit(e->d)))
		return -EINVAL;
	job->eng = eng;
	job->status = -EINPROGRESS;
	spin_lock_irqsave(&e->lock, flags);
	if (!e->ready) {			/* taken down since kai_eng_of() */
		spin_unlock_irqrestore(&e->lock, flags);
		return -ENODEV;
	}
	list_add_tail(&job->node, &e->queue);
	e->queued++;
	kai_kick(e);
	spin_unlock_irqrestore(&e->lock, flags);
	return 0;
}
EXPORT_SYMBOL(kdrv_ai_submit);

static void kai_run_done(struct kdrv_ai_job *job, int status)
{
	complete(job->ctx);
}

int kdrv_ai_run(enum kdrv_ai_eng eng, u64 ll_pa, unsigned int timeout_ms)
{
	DECLARE_COMPLETION_ONSTACK(done);
	struct kdrv_ai_job job = {
		.ll_pa = ll_pa, .timeout_ms = timeout_ms, .done = kai_run_done,
		.ctx = &done,
	};
	int ret = kdrv_ai_submit(eng, &job);

	if (ret)
		return ret;
	wait_for_completion(&done);
	return job.status;
}
EXPORT_SYMBOL(kdrv_ai_run);

/* the jobs on list (taken off an engine's queue) end with st, outside the lock */
static void kai_fail_list(struct list_head *list, int st)
{
	struct kdrv_ai_job *job, *tmp;

	list_for_each_entry_safe(job, tmp, list, node) {
		list_del_init(&job->node);
		job->status = st;
		if (job->done)
			job->done(job, st);
	}
}

unsigned int kdrv_ai_cancel(void *ctx)
{
	unsigned int i, n = 0;

	for (i = 0; i < ARRAY_SIZE(kai_engs); i++) {
		struct kai_eng *e = &kai_engs[i];
		struct kdrv_ai_job *job, *tmp;
		unsigned long flags;
		LIST_HEAD(gone);
		u32 seq = 0;

		if (!e->d)
			continue;
		spin_lock_irqsave(&e->lock, flags);
		list_for_each_entry_safe(job, tmp, &e->queue, node) {
			if (ctx && job->ctx != ctx)
				continue;
			list_move_tail(&job->node, &gone);
			e->queued--;
			n++;
		}
		if (e->cur && (!ctx || e->cur->ctx == ctx)) {
			seq = e->seq;
			n++;
		}
		spin_unlock_irqrestore(&e->lock, flags);
		/* the running list stopped (the engine reset), then the queued ones */
		if (seq)
			kai_finish(e, -ECANCELED, seq);
		kai_fail_list(&gone, -ECANCELED);
	}
	return n;
}
EXPORT_SYMBOL(kdrv_ai_cancel);

void kdrv_ai_engine_reset(enum kdrv_ai_eng eng)
{
	struct kai_eng *e = kai_eng_of(eng);
	bool idle_reset = false;
	unsigned long flags;
	u32 seq = 0;

	if (!e)
		return;

	spin_lock_irqsave(&e->lock, flags);
	if (!e->ready) {			/* taken down since kai_eng_of() */
		spin_unlock_irqrestore(&e->lock, flags);
		return;
	}
	if (e->cur) {
		seq = e->seq;
	} else if (!e->resetting) {
		e->resetting = true;
		idle_reset = true;
	}
	spin_unlock_irqrestore(&e->lock, flags);
	/* a running list fails as a timeout would, and resets the engine */
	if (seq)
		kai_finish(e, -ETIMEDOUT, seq);
	else if (idle_reset)
		kai_reset_unlocked(e);
}
EXPORT_SYMBOL(kdrv_ai_engine_reset);

/*
 * the engine's clock on KAI_CLK_PLL (600 MHz): NA51103's PLL8, as the
 * vendor's cnn_pt_set_clock_rate; NA51068's only parent, PLL2
 */
static void kai_clk_on(struct kai_eng *e)
{
	struct clk *pll;

	e->clk = clk_get(NULL, e->clk_name);
	if (IS_ERR(e->clk)) {
		pr_warn("kdrv_ai: %s: no clock %s\n", e->d->name, e->clk_name);
		e->clk = NULL;
		return;
	}
	pll = clk_get(NULL, KAI_CLK_PLL);
	if (!IS_ERR(pll)) {
		if (clk_set_parent(e->clk, pll))
			pr_warn("kdrv_ai: %s: cannot put %s on " KAI_CLK_PLL "\n", e->d->name,
				e->clk_name);
		clk_put(pll);
	}
	if (clk_prepare_enable(e->clk)) {
		pr_warn("kdrv_ai: %s: cannot enable %s\n", e->d->name, e->clk_name);
		clk_put(e->clk);
		e->clk = NULL;
	}
}

/* the shared SRAM's mux while the CNN has it, and its parent before */
static struct clk *kai_sram_mux, *kai_sram_prev;

/*
 * The CNN's shared SRAM to the CNN, as the vendor's cnn_pt_sram_switch.
 * Without it the CNN computes wrong results, so a CNN that cannot have
 * it is not set up at all.
 */
static int kai_sram_to_cnn(struct device *dev)
{
	struct clk *mux = clk_get(NULL, "cnn_shared_sram");
	struct clk *cnn = clk_get(NULL, "cnn_sram_cnn");
	int ret = -ENODEV;

	if (IS_ERR(mux) || IS_ERR(cnn)) {
		dev_err(dev, "CNN: no clock cnn_shared_sram / cnn_sram_cnn\n");
	} else {
		kai_sram_prev = clk_get_parent(mux);
		ret = clk_set_parent(mux, cnn);
		if (ret)
			dev_err(dev, "CNN: cannot give the shared SRAM to the CNN: %d\n", ret);
	}
	if (!IS_ERR(cnn))
		clk_put(cnn);
	if (ret) {
		kai_sram_prev = NULL;
		if (!IS_ERR(mux))
			clk_put(mux);
		return ret;
	}
	kai_sram_mux = mux;
	return 0;
}

/* and back to whoever had it before */
static void kai_sram_back(void)
{
	if (!kai_sram_mux)
		return;
	if (kai_sram_prev && clk_set_parent(kai_sram_mux, kai_sram_prev))
		pr_warn("kdrv_ai: CNN: cannot give the shared SRAM back\n");
	clk_put(kai_sram_mux);
	kai_sram_mux = NULL;
	kai_sram_prev = NULL;
}

int kai_eng_init(struct platform_device *pdev, enum kdrv_ai_eng eng)
{
	struct kai_eng *e = &kai_engs[eng];
	const struct kai_eng_desc *d = &kai_eng_desc[eng];
	struct resource *res;
	unsigned long flags;
	int ret;

	e->d = d;
	spin_lock_init(&e->lock);
	INIT_LIST_HEAD(&e->queue);
	INIT_DELAYED_WORK(&e->timeout, kai_timeout);
	e->ready = false;
	e->resetting = false;
	res = platform_get_resource(pdev, IORESOURCE_MEM, d->res);
	e->irq = platform_get_irq_optional(pdev, d->res);
	if (e->irq == -EPROBE_DEFER)		/* its interrupt controller is not there yet */
		return -EPROBE_DEFER;
	if (!res || e->irq < 0) {
		dev_warn(&pdev->dev, "%s: no window or interrupt in the tree\n", d->name);
		return -ENODEV;
	}
	e->phys = res->start;
	e->size = resource_size(res);
	snprintf(e->clk_name, sizeof(e->clk_name), "%llx.ai", (unsigned long long)res->start);
	e->base = devm_ioremap(&pdev->dev, res->start, resource_size(res));
	if (!e->base)
		return -ENOMEM;
	kai_clk_on(e);
	if (KAI_CLK_REQUIRED && !e->clk) {
		dev_warn(&pdev->dev, "%s: left out without its clock\n", d->name);
		e->base = NULL;
		return -ENODEV;
	}
	nvt_disable_sram_shutdown(d->sram);
	if (KAI_CNN_SHARED_SRAM && eng == KDRV_AI_ENG_CNN) {
		ret = kai_sram_to_cnn(&pdev->dev);
		if (ret)
			goto undo;
	}
	kai_hw_reset(e);
	ret = devm_request_threaded_irq(&pdev->dev, e->irq, kai_isr, kai_thread, 0,
					d->name, e);
	if (ret) {
		dev_err(&pdev->dev, "%s: irq %d: %d\n", d->name, e->irq, ret);
		goto undo;
	}
	/* only now may jobs come */
	spin_lock_irqsave(&e->lock, flags);
	e->ready = true;
	spin_unlock_irqrestore(&e->lock, flags);
	return 0;

undo:	/* what was turned on above, off again */
	if (eng == KDRV_AI_ENG_CNN)
		kai_sram_back();
	nvt_enable_sram_shutdown(d->sram);
	if (e->clk) {
		clk_disable_unprepare(e->clk);
		clk_put(e->clk);
		e->clk = NULL;
	}
	e->base = NULL;
	return ret;
}

/*
 * Taken down: no new job from here on; the running one stopped and the
 * queued ones ended (-ENODEV, done() called), so no submitter waits for
 * an engine that is gone.
 */
void kai_eng_exit(enum kdrv_ai_eng eng)
{
	struct kai_eng *e = &kai_engs[eng];
	unsigned long flags;
	LIST_HEAD(gone);
	u32 seq = 0;

	if (!e->base)
		return;
	spin_lock_irqsave(&e->lock, flags);
	e->ready = false;
	list_splice_init(&e->queue, &gone);
	e->queued = 0;
	if (e->cur)
		seq = e->seq;
	spin_unlock_irqrestore(&e->lock, flags);
	if (seq)
		kai_finish(e, -ENODEV, seq);
	kai_fail_list(&gone, -ENODEV);
	cancel_delayed_work_sync(&e->timeout);
	/*
	 * No interrupt from here on, and none still in its thread: a list
	 * error's thread resets the engine after dropping the lock. Then no
	 * reset left running (ready is off, so none starts any more).
	 */
	spin_lock_irqsave(&e->lock, flags);
	kai_wr(e, e->d->inte, 0);
	spin_unlock_irqrestore(&e->lock, flags);
	synchronize_irq(e->irq);
	while (READ_ONCE(e->resetting))
		usleep_range(100, 200);
	kai_hw_stop(e);
	/* the last register access: before the clock (and reset) go */
	spin_lock_irqsave(&e->lock, flags);
	e->base = NULL;
	spin_unlock_irqrestore(&e->lock, flags);
	if (eng == KDRV_AI_ENG_CNN)
		kai_sram_back();
	nvt_enable_sram_shutdown(e->d->sram);
	if (e->clk) {
		clk_disable_unprepare(e->clk);
		clk_put(e->clk);
		e->clk = NULL;
	}
}
