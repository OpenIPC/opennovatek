// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_ai: running networks on the NA51103 engines through
 * open_kdrv_ai (include/kdrv_ai/kdrv_ai.h).
 *
 * A network's memory comes from libvendor_ai at REMAP_ADDR: its parameter
 * area (user_parm), the weights (user_model), the I/O buffer (user_buff)
 * and a second area of the parameter area's size for the kernel's copy
 * (kerl_parm), all physically contiguous HDAL buffers. The parameters are
 * copied to kerl_parm, and at PARS_MODEL the copy's addresses are made
 * physical (kflow_ai_net.c); the engines run the copy's link lists. Each
 * run's input buffers go into the first layer's program at INPUT_INIT and
 * come out again at INPUT_UNINIT.
 *
 * The jobs and binds libvendor_ai sets make a graph (kflow_ai_graph.c);
 * PUSH_JOB of the head jobs starts a run, each ready job's link list is
 * queued on its engine, and each list's end makes its children ready.
 * PULL_JOB returns once every job without children has ended: info 0
 * (HD_ERR_EOL: the last job), job_id the last job to end -- or, at the
 * first failure (a broken list, a list that timed out), info -1 / rv -3,
 * as the vendor's kflow reports a failed network.
 *
 * Cache maintenance as a DMA user must: the copy is cleaned after every
 * patch, the I/O buffer cleaned and invalidated before a run and
 * invalidated after it (the engines write it; user space reads it), and
 * around a CPU / DSP layer: cleaned and invalidated when a worker takes
 * it, cleaned when the worker says it ran (before the engines go on).
 *
 * Lifetime: a job submitted to an engine counts in inflight until its
 * done() has returned; dropping a run (kai_knet_abort) ends the
 * network's jobs on the engines (kdrv_ai_cancel) and waits for that
 * before the job storage or the buffers go. Everything but the engines'
 * done() runs under kai_lock (kflow_ai_main.c), PULL_JOB's and the
 * workers' waits excepted.
 */
#include <linux/dma-direction.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/soc/nvt/fmem.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include "kflow_ai_run.h"

static unsigned int kflow_ai_ll_timeout_ms = 5000;
module_param_named(ll_timeout_ms, kflow_ai_ll_timeout_ms, uint, 0644);
MODULE_PARM_DESC(ll_timeout_ms, "a layer's link list timeout (ms)");

struct kai_knet kai_knets[KFLOW_AI_NET_MAX];

/* a buffer libvendor_ai handed in: cacheable kernel mapping */
static void *kai_map_buf(kai_u32 pa, kai_u32 size)
{
	if (!pa || !size)
		return NULL;
	return memremap(pa, size, MEMREMAP_WB);
}

static void kai_unmap_buf(void **va)
{
	if (*va)
		memunmap(*va);
	*va = NULL;
}

static void kai_sync(void *va, kai_u32 size, enum dma_data_direction dir)
{
	if (va && size)
		fmem_dcache_sync(va, size, dir);
}

void kai_knet_init_all(void)
{
	unsigned int i;

	for (i = 0; i < KFLOW_AI_NET_MAX; i++) {
		struct kai_knet *k = &kai_knets[i];

		memset(k, 0, sizeof(*k));
		k->id = i;
		spin_lock_init(&k->lock);
		init_waitqueue_head(&k->pull_wq);
		init_waitqueue_head(&k->cpu_wq);
		init_waitqueue_head(&k->idle_wq);
	}
}

/* ---- memory: REMAP_ADDR / UNMAP_ADDR / PARS_MODEL ---- */

int kai_knet_map(struct kai_knet *k, const VENDOR_AIS_FLOW_MAP_MEM_PARM *m)
{
	kai_knet_unmap(k);
	if (!m->user_parm.pa || !m->user_parm.size || !m->kerl_parm.pa ||
	    m->kerl_parm.size < m->user_parm.size || !m->user_model.pa || !m->user_buff.pa)
		return -EINVAL;
	k->map = *m;
	k->uparm = kai_map_buf(m->user_parm.pa, m->user_parm.size);
	k->parm = kai_map_buf(m->kerl_parm.pa, m->kerl_parm.size);
	k->buf = kai_map_buf(m->user_buff.pa, m->user_buff.size);
	if (!k->uparm || !k->parm || !k->buf) {
		kai_knet_unmap(k);
		return -ENOMEM;
	}
	/* the kernel's copy, as the vendor's nvt_ai_open_net makes it */
	memcpy(k->parm, k->uparm, m->user_parm.size);
	k->parm_size = m->user_parm.size;
	k->mem.parm_pa = m->kerl_parm.pa;
	k->mem.model_pa = m->user_model.pa;
	k->mem.buf_pa = m->user_buff.pa;
	k->mem.model_va = m->user_model.va;
	k->mem.buf_va = m->user_buff.va;
	k->mapped = 1;
	return 0;
}

void kai_knet_unmap(struct kai_knet *k)
{
	kai_knet_abort(k);
	kai_unmap_buf(&k->uparm);
	kai_unmap_buf(&k->parm);
	kai_unmap_buf(&k->buf);
	k->mapped = k->parsed = k->input_set = 0;
	memset(&k->map, 0, sizeof(k->map));
}

/*
 * The kernel's copy made afresh from user_parm and its addresses made
 * physical (PARS_MODEL, UPDATE_PARM); the run's input put back in.
 */
static int kai_knet_copy(struct kai_knet *k)
{
	struct kai_net_user u = {
		.parm_va = k->map.user_parm.va, .parm_pa = k->map.user_parm.pa,
		.model_pa = k->map.user_model.pa, .model_size = k->map.user_model.size,
		.buf_pa = k->map.user_buff.pa, .buf_size = k->map.user_buff.size,
	};
	const char *why;
	int bad;

	memcpy(k->parm, k->uparm, k->parm_size);
	k->mem.physical = kai_net_unmap(k->parm, k->parm_size, &u);
	if (kai_net_check(k->parm, k->parm_size, &why)) {
		pr_err("kflow_ai: proc[%u] model not understood: %s\n", k->id, why);
		return -EINVAL;
	}
	bad = kai_net_patch(k->parm, k->parm_size, &k->mem);
	if (bad < 0)
		return bad;
	if (bad)
		pr_warn("kflow_ai: proc[%u] %d model addresses with unknown tags left as they are\n",
			k->id, bad);
	if (k->input_set && kai_net_input(k->parm, k->parm_size, k->imem, KAI_IMEM_MAX, 1))
		k->input_set = 0;
	kai_sync(k->parm, k->parm_size, DMA_TO_DEVICE);
	return 0;
}

int kai_knet_parse(struct kai_knet *k)
{
	int ret;

	if (!k->mapped)
		return -EINVAL;
	/* a fresh copy: parsing again must not map addresses twice */
	k->input_set = 0;
	k->parsed = 0;
	ret = kai_knet_copy(k);
	if (ret)
		return ret;
	k->parsed = 1;
	k->layers = kai_head(k->parm, KAI_H_MCTRL_NUM);
	if (k->mem.physical)
		pr_info("kflow_ai: proc[%u] parameters mapped by the user library (%u layers)\n",
			k->id, k->layers);
	return 0;
}

/*
 * UPDATE_PARM (vendor nvt_ai_update_layer): libvendor_ai changed a layer
 * in user_parm -- before each run it fits the first layer to the input
 * picture (size, line offsets, scaling, NV12 / NV21) -- and the engines
 * run the kernel's copy: copy again. Not while a run goes on.
 */
int kai_knet_update(struct kai_knet *k, kai_u32 layer)
{
	unsigned long flags;
	int busy, ret;

	if (!k->parsed)
		return -EINVAL;
	spin_lock_irqsave(&k->lock, flags);
	busy = k->g.running;
	spin_unlock_irqrestore(&k->lock, flags);
	if (busy)
		return -EBUSY;
	ret = kai_knet_copy(k);
	if (ret)
		k->parsed = 0;
	k->updates++;
	return ret;
}

/* ---- the run's input: INPUT_INIT / INPUT_UNINIT ---- */

int kai_knet_input(struct kai_knet *k, const u8 *imem, int set)
{
	unsigned long flags;
	int busy, ret;

	if (!k->parsed)
		return -EINVAL;
	/* the first layer's program is the engines' while a run goes on */
	spin_lock_irqsave(&k->lock, flags);
	busy = k->g.running;
	spin_unlock_irqrestore(&k->lock, flags);
	if (busy)
		return -EBUSY;
	if (set) {
		if (k->input_set)	/* a new input without uninit: the old one out first */
			kai_net_input(k->parm, k->parm_size, k->imem, KAI_IMEM_MAX, -1);
		memcpy(k->imem, imem, sizeof(k->imem));
		ret = kai_net_input(k->parm, k->parm_size, k->imem, KAI_IMEM_MAX, 1);
		k->input_set = !ret;
	} else {
		if (!k->input_set)
			return 0;
		ret = kai_net_input(k->parm, k->parm_size, k->imem, KAI_IMEM_MAX, -1);
		k->input_set = 0;
	}
	kai_sync(k->parm, k->parm_size, DMA_TO_DEVICE);
	return ret;
}

/* ---- the graph ---- */

int kai_knet_new_list(struct kai_knet *k, kai_u32 max_jobs, kai_u32 binds)
{
	kai_knet_free_list(k);
	if (!max_jobs || max_jobs > KAI_MAX_JOBS)
		return -EINVAL;
	if (binds < max_jobs * 4)
		binds = max_jobs * 4;		/* the App sends 0 or a count of its own */
	if (binds > KAI_MAX_JOBS * 16)
		binds = KAI_MAX_JOBS * 16;
	k->jobs = kvcalloc(max_jobs, sizeof(*k->jobs), GFP_KERNEL);
	k->kjobs = kvcalloc(max_jobs, sizeof(*k->kjobs), GFP_KERNEL);
	k->bind_from = kvcalloc(binds, sizeof(u32), GFP_KERNEL);
	k->bind_to = kvcalloc(binds, sizeof(u32), GFP_KERNEL);
	k->csr = kvcalloc(binds, sizeof(u32), GFP_KERNEL);
	k->swq[KAI_SW_CPU] = kvcalloc(2 * max_jobs, sizeof(u32), GFP_KERNEL);
	k->swq[KAI_SW_DSP] = k->swq[KAI_SW_CPU] ? k->swq[KAI_SW_CPU] + max_jobs : NULL;
	if (!k->jobs || !k->kjobs || !k->bind_from || !k->bind_to || !k->csr ||
	    !k->swq[KAI_SW_CPU]) {
		kai_knet_free_list(k);
		return -ENOMEM;
	}
	kai_graph_init(&k->g, max_jobs, binds, k->jobs, k->bind_from, k->bind_to, k->csr);
	k->sw_head[KAI_SW_CPU] = k->sw_tail[KAI_SW_CPU] = 0;
	k->sw_head[KAI_SW_DSP] = k->sw_tail[KAI_SW_DSP] = 0;
	k->has_list = 1;
	return 0;
}

void kai_knet_free_list(struct kai_knet *k)
{
	void *jobs, *kjobs, *from, *to, *csr, *swq;
	unsigned long flags;

	kai_knet_abort(k);
	/* detached under the run's lock, so that no done() sees half of it; then freed */
	spin_lock_irqsave(&k->lock, flags);
	jobs = k->jobs;
	kjobs = k->kjobs;
	from = k->bind_from;
	to = k->bind_to;
	csr = k->csr;
	swq = k->swq[KAI_SW_CPU];
	k->jobs = NULL;
	k->kjobs = NULL;
	k->bind_from = k->bind_to = k->csr = NULL;
	k->swq[KAI_SW_CPU] = k->swq[KAI_SW_DSP] = NULL;
	k->has_list = 0;
	memset(&k->g, 0, sizeof(k->g));
	spin_unlock_irqrestore(&k->lock, flags);
	kvfree(jobs);
	kvfree(kjobs);
	kvfree(from);
	kvfree(to);
	kvfree(csr);
	kvfree(swq);
}

/* SET_JOB's info: the user's address of the job's mode-control entry */
kai_u32 kai_knet_layer_of(struct kai_knet *k, kai_u32 info)
{
	kai_u32 off;

	if (!k->mapped || info < k->map.user_parm.va)
		return KAI_JOB_NONE;
	off = info - k->map.user_parm.va;
	if (off < KAI_HEAD_SIZE || (off - KAI_HEAD_SIZE) % KAI_MCTRL_SIZE)
		return KAI_JOB_NONE;
	return (off - KAI_HEAD_SIZE) / KAI_MCTRL_SIZE;
}

/* ---- running ---- */

static void kai_job_done(struct kdrv_ai_job *kj, int status);

/* the run is over; k->lock held: kai_finish() after the unlock */
static void kai_run_over(struct kai_knet *k)
{
	k->result_rv = k->g.rv;
	k->result_job = k->g.last_job;
	k->finish_pending = 1;
	k->run_ns = ktime_to_ns(ktime_sub(ktime_get(), k->run_t0));
}

/* the I/O buffer read back (outside the lock: megabytes), then PULL_JOB woken */
static void kai_finish(struct kai_knet *k)
{
	unsigned long flags;

	if (!READ_ONCE(k->finish_pending))
		return;
	kai_sync(k->buf, k->map.user_buff.size, DMA_FROM_DEVICE);
	spin_lock_irqsave(&k->lock, flags);
	if (k->finish_pending) {
		k->finish_pending = 0;
		k->result_ready = 1;
	}
	spin_unlock_irqrestore(&k->lock, flags);
	wake_up_interruptible(&k->pull_wq);
}

/* the software jobs queued for a worker, not taken yet */
static u32 kai_sw_pending(struct kai_knet *k, int q)
{
	return READ_ONCE(k->sw_tail[q]) - READ_ONCE(k->sw_head[q]);
}

/*
 * Start the ready jobs; k->lock held. A job that cannot start (no layer,
 * no engine) ends at once as failed; once the run has failed (or is
 * over) the jobs still in ready[] are not started.
 */
static void kai_start(struct kai_knet *k, u32 *ready, int n)
{
	while (n > 0) {
		u32 id = ready[--n];
		struct kai_job *j = &k->g.job[id];
		struct kdrv_ai_job *kj = &k->kjobs[id];
		struct kai_layer l;
		int err = -EINVAL, over = 0, more;

		if (!k->g.running || k->g.rv) {
			j->state = KAI_JS_DONE;
			continue;
		}
		if (j->engine_id == 8 || j->engine_id == 9) {
			/* a CPU / DSP layer: user space runs it (WAI_CPU / WAI_DSP, then SIG_) */
			int q = j->engine_id == 9 ? KAI_SW_DSP : KAI_SW_CPU;

			j->state = KAI_JS_RUN;
			j->sw = 1;
			k->swq[q][k->sw_tail[q] % k->g.max_jobs] = id;
			WRITE_ONCE(k->sw_tail[q], k->sw_tail[q] + 1);
			wake_up_interruptible(&k->cpu_wq);
			continue;
		}
		if (j->layer != KAI_JOB_NONE &&
		    !kai_net_layer(k->parm, k->parm_size, j->layer, &l) && kdrv_ai_eng_present(l.eng)) {
			memset(kj, 0, sizeof(*kj));
			kj->ll_pa = k->mem.parm_pa + l.ll_off;
			kj->ll_base = k->mem.parm_pa;
			kj->timeout_ms = kflow_ai_ll_timeout_ms;
			kj->done = kai_job_done;
			kj->ctx = k;
			j->state = KAI_JS_RUN;
			k->inflight++;
			err = kdrv_ai_submit(l.eng, kj);
			if (!err) {
				k->submitted++;
				continue;
			}
			k->inflight--;
		}
		pr_err_ratelimited("kflow_ai: proc[%u] job %u (layer %d, engine %u) cannot run: %d\n",
				   k->id, id, (int)j->layer, j->engine_id, err);
		j->state = KAI_JS_RUN;
		more = kai_run_done(&k->g, id, err, ready + n, KAI_MAX_JOBS - n, &over);
		n += more;
		if (over)
			kai_run_over(k);
	}
}

static void kai_job_done(struct kdrv_ai_job *kj, int status)
{
	struct kai_knet *k = kj->ctx;
	unsigned long flags;
	u32 id;
	int n, over;
	bool idle;

	spin_lock_irqsave(&k->lock, flags);
	id = k->kjobs ? kj - k->kjobs : 0;
	if (!k->kjobs || id >= k->g.max_jobs) {
		spin_unlock_irqrestore(&k->lock, flags);
		goto out;
	}
	k->engine_ns += kj->run_ns;
	n = kai_run_done(&k->g, id, status, k->ready, KAI_MAX_JOBS, &over);
	if (status)
		pr_err_ratelimited("kflow_ai: proc[%u] job %u (layer %u) failed: %d\n", k->id, id,
				   k->g.job[id].layer, status);
	if (over)
		kai_run_over(k);
	else
		kai_start(k, k->ready, n);
	spin_unlock_irqrestore(&k->lock, flags);
	kai_finish(k);
out:
	/* the last touch of the job and the buffers: kai_knet_abort waits for it */
	spin_lock_irqsave(&k->lock, flags);
	idle = !--k->inflight;
	spin_unlock_irqrestore(&k->lock, flags);
	if (idle)
		wake_up(&k->idle_wq);
}

int kai_knet_push(struct kai_knet *k, kai_u32 job_id)
{
	unsigned long flags;
	int n, starting;

	if (!k->has_list || !k->parsed)
		return -EINVAL;
	/*
	 * A run that is over but not finished (its buffer read back, then
	 * the result) is finished first: a push now must neither start DMA
	 * before that read nor have the next pull take this run's result.
	 */
	for (;;) {
		spin_lock_irqsave(&k->lock, flags);
		if (!k->finish_pending)
			break;
		spin_unlock_irqrestore(&k->lock, flags);
		kai_finish(k);
	}
	starting = !k->g.running;
	if (starting && k->result_ready && job_id < k->g.max_jobs &&
	    k->g.job[job_id].state == KAI_JS_DONE) {
		/*
		 * A job of the run that is over and not pulled yet: libvendor_ai
		 * (02.05) pushes every job of a run, not only the heads, and
		 * the run can end before its last pushes. Nothing new.
		 */
		spin_unlock_irqrestore(&k->lock, flags);
		return 0;
	}
	n = kai_run_push(&k->g, job_id, k->ready, KAI_MAX_JOBS);
	if (n < 0) {
		spin_unlock_irqrestore(&k->lock, flags);
		return -EINVAL;
	}
	if (starting && k->g.running) {
		/*
		 * A new run. Its result replaces one never pulled. (A push of a
		 * job with parents starts none, so a late push after a failed
		 * run leaves that run's result for PULL_JOB.)
		 */
		k->result_ready = 0;
		k->run_t0 = ktime_get();
		/* the engines write the I/O buffer: nothing dirty may land on it later */
		kai_sync(k->buf, k->map.user_buff.size, DMA_BIDIRECTIONAL);
	}
	kai_start(k, k->ready, n);
	spin_unlock_irqrestore(&k->lock, flags);
	kai_finish(k);
	return 0;
}

/* PULL_JOB 0xf0000004: wait for the run to be over */
int kai_knet_pull(struct kai_knet *k, VENDOR_AIS_FLOW_JOB_INFO *j)
{
	unsigned long flags;
	u32 stop = READ_ONCE(k->stop);
	int ret;

	ret = wait_event_interruptible(k->pull_wq, READ_ONCE(k->result_ready) ||
				       READ_ONCE(k->stop) != stop);
	if (ret)
		return ret;
	spin_lock_irqsave(&k->lock, flags);
	if (!k->result_ready) {			/* closed while waiting */
		spin_unlock_irqrestore(&k->lock, flags);
		j->rv = -3;
		j->info = KFLOW_AI_PULL_FAIL;
		return 0;
	}
	k->result_ready = 0;
	j->job_id = k->result_job;
	j->wait_ms = 0;
	if (k->result_rv) {
		j->rv = -3;
		j->info = KFLOW_AI_PULL_FAIL;
		k->fails++;
	} else {
		j->rv = 0;
		j->info = KFLOW_AI_PULL_EOL;
		k->oks++;
	}
	spin_unlock_irqrestore(&k->lock, flags);
	return 0;
}

/* WAI_CPU / WAI_DSP: wait (no lock) for a layer of that kind or a stop */
int kai_knet_cpu_wait(struct kai_knet *k, int dsp, u32 stop)
{
	return wait_event_interruptible(k->cpu_wq, kai_sw_pending(k, dsp) ||
					READ_ONCE(k->stop) != stop);
}

/*
 * The next layer of that kind for the worker, kai_lock held (the buffer
 * stays mapped); -EAGAIN when there is none. The engines' results so far
 * made visible to the CPU (cleaned too: another worker's output may be
 * in the cache).
 */
int kai_knet_cpu_take(struct kai_knet *k, int dsp, kai_u32 *job_id)
{
	unsigned long flags;
	u32 id;

	spin_lock_irqsave(&k->lock, flags);
	if (!k->swq[dsp] || !kai_sw_pending(k, dsp)) {
		spin_unlock_irqrestore(&k->lock, flags);
		return -EAGAIN;
	}
	id = k->swq[dsp][k->sw_head[dsp] % k->g.max_jobs];
	WRITE_ONCE(k->sw_head[dsp], k->sw_head[dsp] + 1);
	k->g.job[id].sw = 2;
	spin_unlock_irqrestore(&k->lock, flags);
	kai_sync(k->buf, k->map.user_buff.size, DMA_BIDIRECTIONAL);
	*job_id = id;
	return 0;
}

/*
 * SIG_CPU / SIG_DSP, kai_lock held: the layer a worker took ran. Only a
 * job of the run going on, of that kind, handed to a worker and not
 * signalled yet: a late or wrong reply ends nothing (-EINVAL).
 */
int kai_knet_cpu_sig(struct kai_knet *k, int dsp, kai_u32 job_id)
{
	unsigned long flags;
	int n, over;

	spin_lock_irqsave(&k->lock, flags);
	if (!k->kjobs || !k->g.running || job_id >= k->g.max_jobs ||
	    k->g.job[job_id].state != KAI_JS_RUN || k->g.job[job_id].sw != 2 ||
	    k->g.job[job_id].engine_id != (dsp ? 9u : 8u)) {
		spin_unlock_irqrestore(&k->lock, flags);
		return -EINVAL;
	}
	k->g.job[job_id].sw = 0;
	spin_unlock_irqrestore(&k->lock, flags);
	/* what the worker wrote, out of the cache before the engines read it */
	kai_sync(k->buf, k->map.user_buff.size, DMA_TO_DEVICE);
	spin_lock_irqsave(&k->lock, flags);
	n = kai_run_done(&k->g, job_id, 0, k->ready, KAI_MAX_JOBS, &over);
	if (over)
		kai_run_over(k);
	else
		kai_start(k, k->ready, n);
	spin_unlock_irqrestore(&k->lock, flags);
	kai_finish(k);
	return 0;
}

/*
 * Drop a run (kai_lock held): the graph stopped, then the network's jobs
 * on the engines ended (kdrv_ai_cancel: the running list stopped, the
 * queued ones taken back, each one's done() called), and every done()
 * waited for: after this nothing of the engines' touches the job storage
 * or the buffers.
 */
void kai_knet_abort(struct kai_knet *k)
{
	unsigned long flags;

	if (!k->kjobs)
		return;
	spin_lock_irqsave(&k->lock, flags);
	kai_run_abort(&k->g);
	k->result_ready = 0;
	k->finish_pending = 0;
	k->sw_head[KAI_SW_CPU] = k->sw_tail[KAI_SW_CPU] = 0;
	k->sw_head[KAI_SW_DSP] = k->sw_tail[KAI_SW_DSP] = 0;
	spin_unlock_irqrestore(&k->lock, flags);
	if (READ_ONCE(k->inflight))
		kdrv_ai_cancel(k);
	/* a done() another CPU took from an engine before the cancel */
	wait_event(k->idle_wq, !READ_ONCE(k->inflight));
}

void kai_knet_stop(struct kai_knet *k)
{
	WRITE_ONCE(k->stop, k->stop + 1);
	wake_up_interruptible(&k->pull_wq);
	wake_up_interruptible(&k->cpu_wq);
}
