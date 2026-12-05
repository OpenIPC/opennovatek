// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_ai: the NA51103 AI engines (CNN, NUE, NUE2) running link
 * lists. Each engine takes one list at a time from a FIFO of jobs; its
 * list-end interrupt completes the job and starts the next; a job past
 * its timeout resets the engine and fails.
 *
 * The engine sequences follow Novatek's GPL kdrv_ai of the NT9856x SDK
 * (rtos/code/hdal/vendor/ai/drivers/k_driver/source/kdrv_ai: cnn_lib.c
 * cnn_ll_setmode() / cnn_ll_isr_start() / cnn_ll_pause() / cnn_reset() /
 * cnn_isr(), and the nue_lib.c / nue2_lib.c ones; Copyright Novatek
 * Microelectronics Corp., distributed with the GPL kdrv_ai module),
 * rewritten for Linux and the NA51103 register layout (kdrv_ai_regs.h):
 *
 *   start:  interrupts off, status cleared; list address (and base, and
 *           NA51103's bits 35:32); list interrupts on; control LL_FIRE
 *   done:   status & enable, written back; list end -> 0, list error ->
 *           -EIO; LL_FIRE and LL_TERMINATE cleared (cnn_ll_pause)
 *   reset:  DMA disable, wait for idle, software reset pulse, DMA enable
 *           (cnn_reset), interrupts off and status cleared
 *
 * Clocks and SRAM as the vendor's kdrv_ai: each engine's clock from the
 * board tree ("f0400000.ai" for the CNN, ...) on PLL8 (600 MHz) and its
 * SRAM out of shutdown (nvt_disable_sram_shutdown) while the module is
 * loaded.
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

static struct kai_eng *kai_eng_of(enum kdrv_ai_eng eng)
{
	if (eng == KDRV_AI_ENG_CNN2)
		eng = KDRV_AI_ENG_CNN;
	if ((unsigned int)eng >= ARRAY_SIZE(kai_engs) || !kai_engs[eng].base)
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
		if (kai_rd(e, d->dma) & (1u << d->idle_bit))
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
	kai_wr(e, KAI_CTRL, (kai_rd(e, KAI_CTRL) & ~KAI_CTRL_START) | KAI_CTRL_LL_FIRE);
	mod_delayed_work(system_wq, &e->timeout, msecs_to_jiffies(kai_job_timeout(job)));
}

/* take the next queued job, if the engine is free; lock held */
static void kai_kick(struct kai_eng *e)
{
	if (e->cur || list_empty(&e->queue))
		return;
	e->cur = list_first_entry(&e->queue, struct kdrv_ai_job, node);
	list_del_init(&e->cur->node);
	e->queued--;
	kai_hw_start(e);
}

/*
 * The running job ended with status st -- if it is still the one started
 * as seq (0: whichever runs; a late interrupt or timeout must not end the
 * next job) -- done() outside the lock.
 */
static void kai_finish(struct kai_eng *e, int st, u32 seq)
{
	struct kdrv_ai_job *job;
	unsigned long flags;

	spin_lock_irqsave(&e->lock, flags);
	job = e->cur;
	if (!job || (seq && seq != e->seq)) {
		spin_unlock_irqrestore(&e->lock, flags);
		return;
	}
	cancel_delayed_work(&e->timeout);
	kai_hw_stop(e);
	if (st == -ETIMEDOUT || st == -EIO)
		kai_hw_reset(e);
	job->status = st;
	job->run_ns = ktime_to_ns(ktime_sub(ktime_get(), e->t_start));
	e->busy_ns += job->run_ns;
	e->jobs++;
	if (st == -EIO)
		e->errors++;
	else if (st == -ETIMEDOUT)
		e->timeouts++;
	e->cur = NULL;
	kai_kick(e);
	spin_unlock_irqrestore(&e->lock, flags);
	if (job->done)
		job->done(job, st);
}

static irqreturn_t kai_isr(int irq, void *data)
{
	struct kai_eng *e = data;
	u32 st = kai_rd(e, e->d->ints) & kai_rd(e, e->d->inte);

	if (!st)
		return IRQ_NONE;
	kai_wr(e, e->d->ints, st);
	e->last_ints = st;
	if (!(st & KAI_INT_LL))
		return IRQ_HANDLED;
	kai_wr(e, e->d->inte, 0);
	e->pending_st = st;
	e->irq_seq = e->seq;
	return IRQ_WAKE_THREAD;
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
	if (!job->ll_pa || (job->ll_pa & 3))
		return -EINVAL;
	job->eng = eng;
	job->status = -EINPROGRESS;
	spin_lock_irqsave(&e->lock, flags);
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

unsigned int kdrv_ai_cancel(void *ctx)
{
	unsigned int i, n = 0;

	for (i = 0; i < ARRAY_SIZE(kai_engs); i++) {
		struct kai_eng *e = &kai_engs[i];
		struct kdrv_ai_job *job, *tmp;
		unsigned long flags;

		if (!e->base)
			continue;
		spin_lock_irqsave(&e->lock, flags);
		list_for_each_entry_safe(job, tmp, &e->queue, node) {
			if (ctx && job->ctx != ctx)
				continue;
			list_del_init(&job->node);
			e->queued--;
			n++;
		}
		spin_unlock_irqrestore(&e->lock, flags);
	}
	return n;
}
EXPORT_SYMBOL(kdrv_ai_cancel);

void kdrv_ai_engine_reset(enum kdrv_ai_eng eng)
{
	struct kai_eng *e = kai_eng_of(eng);
	unsigned long flags;
	u32 seq = 0;

	if (!e)
		return;
	spin_lock_irqsave(&e->lock, flags);
	if (e->cur)
		seq = e->seq;
	else
		kai_hw_reset(e);
	spin_unlock_irqrestore(&e->lock, flags);
	/* a running list fails as a timeout would, and resets the engine */
	if (seq)
		kai_finish(e, -ETIMEDOUT, seq);
}
EXPORT_SYMBOL(kdrv_ai_engine_reset);

/* the engine's clock on PLL8 (600 MHz), as the vendor's cnn_pt_set_clock_rate */
static void kai_clk_on(struct kai_eng *e)
{
	struct clk *pll;

	e->clk = clk_get(NULL, e->d->clk);
	if (IS_ERR(e->clk)) {
		pr_warn("kdrv_ai: %s: no clock %s\n", e->d->name, e->d->clk);
		e->clk = NULL;
		return;
	}
	pll = clk_get(NULL, "pll8");
	if (!IS_ERR(pll)) {
		if (clk_set_parent(e->clk, pll))
			pr_warn("kdrv_ai: %s: cannot put %s on pll8\n", e->d->name, e->d->clk);
		clk_put(pll);
	}
	if (clk_prepare_enable(e->clk)) {
		pr_warn("kdrv_ai: %s: cannot enable %s\n", e->d->name, e->d->clk);
		clk_put(e->clk);
		e->clk = NULL;
	}
}

int kai_eng_init(struct platform_device *pdev, enum kdrv_ai_eng eng)
{
	struct kai_eng *e = &kai_engs[eng];
	const struct kai_eng_desc *d = &kai_eng_desc[eng];
	struct resource *res;
	int ret;

	e->d = d;
	spin_lock_init(&e->lock);
	INIT_LIST_HEAD(&e->queue);
	INIT_DELAYED_WORK(&e->timeout, kai_timeout);
	res = platform_get_resource(pdev, IORESOURCE_MEM, d->res);
	e->irq = platform_get_irq_optional(pdev, d->res);
	if (!res || e->irq < 0) {
		dev_warn(&pdev->dev, "%s: no window or interrupt in the tree\n", d->name);
		return -ENODEV;
	}
	e->phys = res->start;
	e->size = resource_size(res);
	e->base = devm_ioremap(&pdev->dev, res->start, resource_size(res));
	if (!e->base)
		return -ENOMEM;
	kai_clk_on(e);
	nvt_disable_sram_shutdown(d->sram);
	kai_hw_reset(e);
	ret = devm_request_threaded_irq(&pdev->dev, e->irq, kai_isr, kai_thread, 0,
					d->name, e);
	if (ret) {
		dev_err(&pdev->dev, "%s: irq %d: %d\n", d->name, e->irq, ret);
		e->base = NULL;
		return ret;
	}
	return 0;
}

void kai_eng_exit(enum kdrv_ai_eng eng)
{
	struct kai_eng *e = &kai_engs[eng];

	if (!e->base)
		return;
	kdrv_ai_engine_reset(eng);
	cancel_delayed_work_sync(&e->timeout);
	kai_hw_stop(e);
	nvt_enable_sram_shutdown(e->d->sram);
	if (e->clk) {
		clk_disable_unprepare(e->clk);
		clk_put(e->clk);
	}
}
