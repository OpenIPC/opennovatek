// SPDX-License-Identifier: GPL-2.0
/*
 * open_em: the job flow.
 *
 * em_putjob() hands a job chain to its entity at once, or, while jobs of
 * the same fd are queued or preprocess hooks are pending, queues it for
 * the putjob thread (which runs the hooks first). The entity calls
 * job->callback (em_callback) when the chain is done; em_callback queues
 * it for the callback tasklet (realtime entities) or thread, which runs
 * the postprocess hooks (thread only), passes the results downstream
 * (merge_buf_out), keeps the per-fd counters and calls job->src_callback.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/kthread.h>
#include <linux/interrupt.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <kflow_common/ms.h>
#include <nvt_drv_sys.h>
#include "em_int.h"

int em_preprocess_enabled = 1, em_postprocess_enabled = 1;

static LIST_HEAD(pj_list);
static DEFINE_SPINLOCK(pj_lock);
static DECLARE_WAIT_QUEUE_HEAD(pj_wait);
static struct task_struct *pj_task;

static LIST_HEAD(cb_list);
static DEFINE_SPINLOCK(cb_lock);
static DECLARE_WAIT_QUEUE_HEAD(cb_wait);
static struct task_struct *cb_task;
static struct tasklet_struct cb_tasklet;

DEFINE_SPINLOCK(em_stat_lock);	/* container job/fail counters */
LIST_HEAD(em_buf_handles);
DEFINE_SPINLOCK(em_buf_lock);
struct buffer_operations em_buf_ops;

#define job_of_pj(l) container_of((struct em_list *)(l), struct video_entity_job_t, putjob_list)
#define job_of_cb(l) container_of((struct em_list *)(l), struct video_entity_job_t, callback_list)

#define EM_CHAIN_MAX	32

#define for_each_job(j, root) for ((j) = (root); (j); (j) = (j)->next_job)

static struct em_container *job_container(struct video_entity_job_t *j)
{
	return j->container;
}

/* ---- pre/postprocess hooks ---- */

static int queue_process(int fd, int high_priority, em_process_fn func, void *priv, bool post)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	struct em_container *c;
	struct em_process *p;
	unsigned long flags;

	if (!(post ? em_postprocess_enabled : em_preprocess_enabled))
		return -1;
	if (!e || !func) {
		em_err("em_queue_%sprocess error entity fd 0x%x\n", post ? "post" : "pre", fd);
		return -1;
	}
	c = em_container_get(e, fd, true);
	if (!c)
		return -1;
	p = ms_cache_alloc(em_cache.process, sizeof(*p));
	if (!p) {
		em_err("Error allocate process_work\n");
		return -1;
	}
	p->high_priority = high_priority;
	p->func = func;
	p->priv = priv;
	spin_lock_irqsave(&em_process_lock, flags);
	list_add_tail(&p->list, post ? &c->post_list : &c->pre_list);
	spin_unlock_irqrestore(&em_process_lock, flags);
	return 0;
}

static int dequeue_process(int fd, em_process_fn func, bool post)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	struct em_process *p, *n;
	struct em_container *c;
	unsigned long flags;
	LIST_HEAD(gone);
	int ret = -1;

	if (!e) {
		em_err("em_dequeue_%sprocess error entity fd 0x%x\n", post ? "post" : "pre", fd);
		return -1;
	}
	c = em_container_get(e, fd, true);
	if (!c)
		return -1;
	spin_lock_irqsave(&em_process_lock, flags);
	list_for_each_entry_safe(p, n, post ? &c->post_list : &c->pre_list, list)
		if (p->func == func) {
			list_move(&p->list, &gone);
			ret = 0;
		}
	spin_unlock_irqrestore(&em_process_lock, flags);
	list_for_each_entry_safe(p, n, &gone, list)
		ms_cache_free(em_cache.process, p);
	return ret;
}

static int check_process(int fd, bool post)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	struct em_container *c;
	unsigned long flags;
	int ret;

	if (!e) {
		em_err("em_check_%sprocess error entity fd 0x%x\n", post ? "post" : "pre", fd);
		return -1;
	}
	c = em_container_get(e, fd, true);
	if (!c)
		return -1;
	spin_lock_irqsave(&em_process_lock, flags);
	ret = !list_empty(post ? &c->post_list : &c->pre_list);
	spin_unlock_irqrestore(&em_process_lock, flags);
	return ret;
}

int em_queue_preprocess(int fd, int high_priority, em_process_fn func, void *priv_param)
{
	return queue_process(fd, high_priority, func, priv_param, false);
}
EXPORT_SYMBOL(em_queue_preprocess);

int em_queue_postprocess(int fd, int high_priority, em_process_fn func, void *priv_param)
{
	return queue_process(fd, high_priority, func, priv_param, true);
}
EXPORT_SYMBOL(em_queue_postprocess);

int em_dequeue_preprocess(int fd, em_process_fn func)
{
	return dequeue_process(fd, func, false);
}
EXPORT_SYMBOL(em_dequeue_preprocess);

int em_dequeue_postprocess(int fd, em_process_fn func)
{
	return dequeue_process(fd, func, true);
}
EXPORT_SYMBOL(em_dequeue_postprocess);

int em_check_preprocess(int fd)
{
	return check_process(fd, false);
}
EXPORT_SYMBOL(em_check_preprocess);

int em_check_postprocess(int fd)
{
	return check_process(fd, true);
}
EXPORT_SYMBOL(em_check_postprocess);

/*
 * Ours (the vendor's em has no such call): fn, as a hook, on the newest
 * job of fd still at its entity, under em_stat_lock (fn must not sleep;
 * the job cannot complete meanwhile). A display's newest job is the
 * picture on the screen: open_vpd hands it out to a pull while the line
 * is paused. fn's result, or -1 when no job of fd is at its entity.
 */
int em_peek_putjob(int fd, em_process_fn fn, void *priv_param)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	struct em_container *c = e ? em_container_get(e, fd, false) : NULL;
	struct video_entity_job_t *j;
	unsigned long flags;
	int ret = -1;

	if (!c || !fn)
		return -1;
	spin_lock_irqsave(&em_stat_lock, flags);
	j = c->last_put;
	if (j)
		ret = fn(j->fd, j->ver, &j->in_prop, &j->out_prop, &j->in_buf.buf[0],
			 &j->out_buf.buf[0], &j->in_buf.buf[1], &j->out_buf.buf[1],
			 (unsigned int)j->root_time, priv_param ? priv_param : j);
	spin_unlock_irqrestore(&em_stat_lock, flags);
	return ret;
}
EXPORT_SYMBOL(em_peek_putjob);

#define EM_PROCESS_BATCH	32

/* runs (and drops) the hooks queued for the job's fd; process context */
void em_run_process(struct video_entity_job_t *job, bool post)
{
	struct em_container *c = job_container(job);
	struct em_process *batch[EM_PROCESS_BATCH];
	int prio[EM_PROCESS_BATCH], order[EM_PROCESS_BATCH];
	struct list_head *head = post ? &c->post_list : &c->pre_list;
	unsigned long flags;
	int i, n;

	do {
		n = 0;
		spin_lock_irqsave(&em_process_lock, flags);
		while (n < EM_PROCESS_BATCH && !list_empty(head)) {
			batch[n] = list_first_entry(head, struct em_process, list);
			list_del(&batch[n]->list);
			prio[n] = batch[n]->high_priority;
			n++;
		}
		spin_unlock_irqrestore(&em_process_lock, flags);
		em_process_order(prio, n, order);
		for (i = 0; i < n; i++) {
			struct em_process *p = batch[order[i]];

			em_log(2, "em_user_%sprocess fd 0x%x jid(%u)\n", post ? "post" : "pre",
			       job->fd, job->id);
			p->func(job->fd, job->ver, &job->in_prop, &job->out_prop,
				&job->in_buf.buf[0], &job->out_buf.buf[0],
				&job->in_buf.buf[1], &job->out_buf.buf[1],
				(unsigned int)job->root_time, p->priv ? p->priv : job);
			ms_cache_free(em_cache.process, p);
		}
	} while (n == EM_PROCESS_BATCH);
}

static bool chain_has_pre(struct video_entity_job_t *root)
{
	struct video_entity_job_t *j;
	unsigned long flags;
	bool ret = false;

	spin_lock_irqsave(&em_process_lock, flags);
	for_each_job(j, root)
		if (!list_empty(&job_container(j)->pre_list))
			ret = true;
	spin_unlock_irqrestore(&em_process_lock, flags);
	return ret;
}

static bool chain_has_post(struct video_entity_job_t *root)
{
	struct video_entity_job_t *j;
	unsigned long flags;
	bool ret = false;

	spin_lock_irqsave(&em_process_lock, flags);
	for_each_job(j, root)
		if (!list_empty(&job_container(j)->post_list))
			ret = true;
	spin_unlock_irqrestore(&em_process_lock, flags);
	return ret;
}

int video_preprocess(struct video_entity_job_t *ongoing_job, void *param)
{
	const struct em_type *t;

	if (!ongoing_job || !ongoing_job->entity) {
		em_err("invalid preprocess job %p\n", ongoing_job);
		return -1;
	}
	if (!(ongoing_job->internal_flags & FLAGS_PUTJOB)) {
		em_err("invalid preprocess job, maybe %s jid(%d)\n",
		       ((struct video_entity_t *)ongoing_job->entity)->name, ongoing_job->id);
		return -1;
	}
	t = entity_type(ongoing_job->entity);
	return t && t->preprocess ? t->preprocess(ongoing_job, param) : 0;
}
EXPORT_SYMBOL(video_preprocess);

int video_postprocess(struct video_entity_job_t *finish_job, void *param)
{
	const struct em_type *t;

	if (!finish_job || !finish_job->entity) {
		em_err("invalid postprocess job %p\n", finish_job);
		return -1;
	}
	if (!(finish_job->internal_flags & FLAGS_PUTJOB)) {
		em_err("invalid postprocess job, maybe %s jid(%d)\n",
		       ((struct video_entity_t *)finish_job->entity)->name, finish_job->id);
		return -1;
	}
	t = entity_type(finish_job->entity);
	return t && t->postprocess ? t->postprocess(finish_job, param) : 0;
}
EXPORT_SYMBOL(video_postprocess);

/* ---- putjob ---- */

/* entity and container of every job of the chain */
static int chain_init(struct video_entity_job_t *root)
{
	struct video_entity_job_t *j;

	for_each_job(j, root) {
		struct video_entity_t *e;

		if (j->entity && j->container)
			continue;
		e = em_entity_by_fd(j->fd);
		if (!e) {
			em_err("Error find fd(0x%x) jid(%d)\n", j->fd, j->id);
			return -1;
		}
		j->container = em_container_get(e, j->fd, false);
		if (!j->container) {
			em_err("Error init fd(0x%x) jid(%d) container value\n", j->fd, j->id);
			return -1;
		}
		j->entity = e;
	}
	return 0;
}

static int putjob_process(struct video_entity_job_t *root, bool from_thread)
{
	struct video_entity_t *e = root->entity;
	struct video_entity_job_t *j, *k;
	unsigned int fd, id;
	unsigned long flags;
	int ret;

	/* count and flag every job first, so that a failure below can complete them all */
	for_each_job(j, root) {
		spin_lock_irqsave(&em_stat_lock, flags);
		job_container(j)->put_job_count++;
		job_container(j)->last_put = j;
		spin_unlock_irqrestore(&em_stat_lock, flags);
		j->status = JOB_STATUS_ONGOING;
		if (!j->callback)
			j->callback = em_callback;
		if (j->in_prop.p && j->in_prop.max_p_num)
			em_props_end(&j->in_prop, 0);
		if (j->out_prop.p && j->out_prop.max_p_num)
			em_props_end(&j->out_prop, 0);
		if (j->out_buf.buf[0].buf_prop.p && j->out_buf.buf[0].buf_prop.max_p_num)
			em_props_end((struct video_properties_t *)&j->out_buf.buf[0].buf_prop, 0);
		j->internal_flags = FLAGS_PUTJOB | (j == root ? FLAGS_ROOTJOB : 0) |
				    (j->is_trigger_mode == 1 ? FLAGS_TRIGGER_MODE : 0);
	}
	for_each_job(j, root) {
		const struct em_type *t = entity_type(j->entity);

		if (t && t->prepare_job_in && t->prepare_job_in(j) < 0) {
			em_err("Error prepare job_in %s_%u_%u_%u fd 0x%x\n",
			       ((struct video_entity_t *)j->entity)->name, EM_FD_CHIP(j->fd),
			       EM_FD_ENGINE(j->fd), EM_FD_MINOR(j->fd), j->fd);
			if (!from_thread) {
				/* the caller gets -1 and keeps the chain */
				for_each_job(k, root) {
					spin_lock_irqsave(&em_stat_lock, flags);
					job_container(k)->put_job_count--;
					if (job_container(k)->last_put == k)
						job_container(k)->last_put = NULL;
					spin_unlock_irqrestore(&em_stat_lock, flags);
					k->internal_flags = 0;
				}
				return -1;
			}
			/* em_putjob() returned 0 long ago: complete the chain as failed */
			for_each_job(k, root)
				k->status = JOB_STATUS_FAIL;
			root->callback(root);
			return -1;
		}
		if (from_thread && em_preprocess_enabled)
			em_run_process(j, false);
	}

	em_log(2, "em_pj %s fd 0x%x jid(%u) ver(%u)\n", e->name, root->fd, root->id, root->ver);
	/* the entity may complete the chain, and its owner free it, before putjob returns */
	fd = root->fd;
	id = root->id;
	spin_lock_irqsave(&em_ops_lock, flags);
	ret = e->ops->putjob(root);
	spin_unlock_irqrestore(&em_ops_lock, flags);
	/*
	 * An entity that was called completes every job of the chain, failed
	 * ones included: vcap316 fails the jobs it cannot queue through its
	 * normal callback even when it returns -1. So a negative return is only
	 * logged, as by the vendor; treating it as "not taken" would complete
	 * those jobs twice.
	 */
	if (ret < 0)
		pr_warn("em: [Warning] Should not %s_%u_%u_%u jid(%u) status(%d)!\n", e->name,
			EM_FD_CHIP(fd), EM_FD_ENGINE(fd), EM_FD_MINOR(fd), id, ret);
	return 0;
}

static void chain_list_count(struct video_entity_job_t *root, int d)
{
	struct video_entity_job_t *j;

	for_each_job(j, root)
		job_container(j)->list_count += d;
}

static bool chain_queued(struct video_entity_job_t *root)
{
	struct video_entity_job_t *j;

	for_each_job(j, root)
		if (job_container(j)->list_count)
			return true;
	return false;
}

int em_putjob(struct video_entity_job_t *job)
{
	unsigned long flags;

	if (!job || chain_init(job) < 0)
		return -1;
	em_log(2, "GS->EM jid(%u) pri(%d)\n", job->id, job->priority);
	if (job->priority != PRIORITY_FORCE) {
		spin_lock_irqsave(&pj_lock, flags);
		if (chain_queued(job) || chain_has_pre(job)) {
			list_add_tail(job_pj_link(job), &pj_list);
			chain_list_count(job, 1);
			spin_unlock_irqrestore(&pj_lock, flags);
			wake_up(&pj_wait);
			return 0;
		}
		spin_unlock_irqrestore(&pj_lock, flags);
	}
	return putjob_process(job, false);
}
EXPORT_SYMBOL(em_putjob);

static int putjob_thread(void *unused)
{
	set_user_nice(current, MIN_NICE);
	while (!kthread_should_stop()) {
		struct em_container *held[EM_CHAIN_MAX];
		struct video_entity_job_t *root, *j;
		unsigned long flags;
		int n;

		wait_event_interruptible_timeout(pj_wait, !list_empty(&pj_list) ||
						 kthread_should_stop(), HZ);
		for (;;) {
			spin_lock_irqsave(&pj_lock, flags);
			if (list_empty(&pj_list)) {
				spin_unlock_irqrestore(&pj_lock, flags);
				break;
			}
			root = job_of_pj(pj_list.next);
			list_del_init(job_pj_link(root));
			/*
			 * the chain may be completed and freed by its owner before
			 * putjob_process() returns: note its containers now (they
			 * stay allocated while list_count holds them busy)
			 */
			n = 0;
			for_each_job(j, root) {
				if (n < EM_CHAIN_MAX)
					held[n++] = job_container(j);
				else
					job_container(j)->list_count--;
			}
			spin_unlock_irqrestore(&pj_lock, flags);

			putjob_process(root, true);

			spin_lock_irqsave(&pj_lock, flags);
			while (n)
				held[--n]->list_count--;
			spin_unlock_irqrestore(&pj_lock, flags);
		}
	}
	return 0;
}

/* ---- completion ---- */

static void do_sync(struct em_container *c)
{
	if (c->sync_target_fd && !c->sync_target) {
		struct video_entity_t *e = em_entity_by_fd(c->sync_target_fd);

		if (e)
			c->sync_target = em_container_get(e, c->sync_target_fd, false);
		if (!c->sync_target)
			em_log(1, "Sync target(0x%x) container not found.\n", c->sync_target_fd);
	}
	if (c->latency_target)
		c->latency_target->latest_src_root_time = c->last_root_time;
}

static void handle_callback(struct video_entity_job_t *root)
{
	struct video_entity_job_t *j;
	unsigned long flags;

	for_each_job(j, root) {
		const struct em_type *t = entity_type(j->entity);
		struct em_container *c = job_container(j);

		if (t && t->merge_buf_out && j->status != JOB_STATUS_FAIL &&
		    t->merge_buf_out(j) < 0)
			em_err("Error merge_buf_out_property fd 0x%x jid(%u)\n", j->fd, j->id);
		spin_lock_irqsave(&em_stat_lock, flags);
		c->put_job_count--;
		if (c->last_put == j)
			c->last_put = NULL;
		if (j->status == JOB_STATUS_FAIL)
			c->fail_count++;
		spin_unlock_irqrestore(&em_stat_lock, flags);
		if (j->root_time)
			c->last_root_time = j->root_time;
		do_sync(c);
	}
	em_log(1, "EM->GS cbk fd 0x%x jid(%u)\n", root->fd, root->id);
	if (root->src_callback)
		root->src_callback(root);
}

/* runs the queued completions; in the tasklet, those needing postprocess go to the thread */
static void callback_process(bool thread)
{
	for (;;) {
		struct video_entity_job_t *root = NULL, *j;
		struct em_container *rc = NULL;
		struct list_head *l;
		unsigned long flags;
		bool defer = false;

		spin_lock_irqsave(&cb_lock, flags);
		list_for_each(l, &cb_list) {
			struct video_entity_job_t *r = job_of_cb(l);

			if (job_container(r)->ongoing_callback)
				continue;
			if (!thread && chain_has_post(r)) {
				defer = true;
				continue;
			}
			root = r;
			break;
		}
		if (root) {
			list_del_init(job_cb_link(root));
			rc = job_container(root);
			rc->ongoing_callback = 1;
		}
		spin_unlock_irqrestore(&cb_lock, flags);
		if (defer)
			wake_up(&cb_wait);
		if (!root)
			return;

		if (thread && em_postprocess_enabled)
			for_each_job(j, root)
				em_run_process(j, true);
		/* the chain belongs to its owner again once src_callback ran: not touched after */
		handle_callback(root);

		spin_lock_irqsave(&cb_lock, flags);
		rc->ongoing_callback = 0;
		spin_unlock_irqrestore(&cb_lock, flags);
	}
}

static void cb_tasklet_fn(struct tasklet_struct *t)
{
	callback_process(false);
}

static int callback_thread(void *unused)
{
	set_user_nice(current, MIN_NICE);
	while (!kthread_should_stop()) {
		wait_event_interruptible_timeout(cb_wait, !list_empty(&cb_list) ||
						 kthread_should_stop(), HZ);
		callback_process(true);
	}
	return 0;
}

/* job->callback of em_putjob() jobs: the entity is done with the chain (any context) */
int em_callback(void *p)
{
	struct video_entity_job_t *job = p;
	struct video_entity_t *e;
	unsigned long flags;
	bool tasklet;

	if (!job || !job->entity || !job->container) {
		em_err("invalid em_callback job %p\n", job);
		return 0;
	}
	e = job->entity;
	if (!(job->internal_flags & FLAGS_PUTJOB)) {
		em_err("invalid em_callback job, maybe %s jid(%d)\n", e->name, job->id);
		return 0;
	}
	job->internal_flags = 0;
	em_log(1, "em_cbk %s fd 0x%x jid(%u) st(%d)\n", e->name, job->fd, job->id, job->status);
	/*
	 * Decide before queueing: once the job is on cb_list the callback
	 * thread may complete and free its chain at any moment (it also wakes
	 * on its own every second), so the job must not be touched after.
	 */
	tasklet = e->realtime == REALTIME_TASKLET && !chain_has_post(job);
	spin_lock_irqsave(&cb_lock, flags);
	list_add_tail(job_cb_link(job), &cb_list);
	spin_unlock_irqrestore(&cb_lock, flags);
	if (tasklet)
		tasklet_schedule(&cb_tasklet);
	else
		wake_up(&cb_wait);
	return 0;
}

/* ---- stop, counters ---- */

int em_stopjob(int fd)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	unsigned long flags;
	int ret;

	if (!e)
		return 0;
	printm("EM", "stopjob %s_%u_%u_%u\n", e->name, EM_FD_CHIP(fd), EM_FD_ENGINE(fd),
	       EM_FD_MINOR(fd));
	spin_lock_irqsave(&em_ops_lock, flags);
	ret = e->ops->stop(fd);
	spin_unlock_irqrestore(&em_ops_lock, flags);
	em_get_entity_fail_count(fd);
	return ret;
}
EXPORT_SYMBOL(em_stopjob);

/* failed jobs of fd since the last call */
unsigned int em_get_entity_fail_count(int fd)
{
	struct video_entity_t *e = em_entity_by_fd(fd);
	struct em_container *c;
	unsigned long flags;
	unsigned int n;

	if (!e)
		return 0;
	c = em_container_get(e, fd, false);
	if (!c)
		return 0;
	spin_lock_irqsave(&em_stat_lock, flags);
	n = c->fail_count;
	c->fail_count = 0;
	spin_unlock_irqrestore(&em_stat_lock, flags);
	return n;
}
EXPORT_SYMBOL(em_get_entity_fail_count);

/* ---- buffers ---- */

int em_register_buffer_ops(struct buffer_operations *ops)
{
	if (ops)
		em_buf_ops = *ops;
	else
		memset(&em_buf_ops, 0, sizeof(em_buf_ops));
	return 0;
}
EXPORT_SYMBOL(em_register_buffer_ops);

int em_register_clock(int fd, void *clk)
{
	struct video_entity_t *e = em_entity_by_fd(fd);

	if (!e || !e->ops->register_clock)
		return -1;
	return e->ops->register_clock(clk);
}
EXPORT_SYMBOL(em_register_clock);

int video_process_tick(void *clk, unsigned int last_process_jiffies,
		       struct video_entity_job_t *last_process_job)
{
	if (!clk) {
		printm("EM", "Refer clk may be turned-off.\n");
		return 0;
	}
	if (!em_buf_ops.entity_clock_tick)
		return 0;
	return em_buf_ops.entity_clock_tick(clk, last_process_jiffies, last_process_job);
}
EXPORT_SYMBOL(video_process_tick);

static void handle_unlink(struct em_buf_handle *h)
{
	unsigned long flags;

	spin_lock_irqsave(&em_buf_lock, flags);
	list_del_init(&h->list);
	spin_unlock_irqrestore(&em_buf_lock, flags);
}

/* index 0: both buffers, 1: buf[0], 2: buf[1] */
static void *reserve(struct video_entity_job_t *job, int dir, int index)
{
	struct video_bufinfo_t *bi;
	struct em_buf_handle *h;
	struct em_container *c;
	const struct em_type *t;
	unsigned long flags;
	int i, ret;

	if (!job || !job->entity || !job->container) {
		em_err("invalid video_reserve job %p\n", job);
		return NULL;
	}
	if (!(job->internal_flags & FLAGS_PUTJOB)) {
		em_err("invalid video_reserve job, maybe %s jid(%d)\n",
		       ((struct video_entity_t *)job->entity)->name, job->id);
		return NULL;
	}
	if (dir != 0 && dir != 1) {
		em_err("video_reserve_buffer, error dir(%d) value!\n", dir);
		return NULL;
	}
	c = job->container;
	t = entity_type(job->entity);
	h = ms_cache_alloc(em_cache.buf_handle, sizeof(*h));
	if (!h) {
		em_err("video buffer handle allocated fail!\n");
		return NULL;
	}
	memset(h, 0, sizeof(*h));
	h->magic = EM_BUF_MAGIC;
	h->dir = dir;
	h->index = index;
	h->in_use = 1;
	h->bitmap = (unsigned int)MS_EM << t->index;
	h->jid = job->id;
	h->fd = job->fd;
	h->container = c;
	INIT_LIST_HEAD(&h->list);

	bi = dir ? &job->out_buf : &job->in_buf;
	if (bi->buf[0].behavior_bitmap & EM_BEHAVIOR_NO_RESERVE) {
		h->bypass = 1;
		return h;
	}
	if (bi->count <= 0 || bi->count > EM_MAX_BUF_COUNT) {
		em_err("video_reserve_buffer error fd 0x%x jid(%d) count(%d)\n", job->fd, job->id,
		       bi->count);
		goto fail;
	}
	h->buf_info.fd = bi->fd;
	h->buf_info.count = bi->count;
	for (i = 0; i < bi->count; i++) {
		h->buf_info.buf[i].addr_pa = bi->buf[i].addr_pa;
		h->buf_info.buf[i].ddr_id = bi->buf[i].ddr_id;
	}
	h->pa = bi->buf[0].addr_pa;

	if (job->internal_flags & FLAGS_TRIGGER_MODE) {
		/* user jobs: the reserve/free functions of the job's own work, buffer 0 only */
		const struct video_user_work_t *w = job->em_user_priv;

		if (index == 2) {
			em_err("Only support to reserve index0 when trigger mode, val(%d)\n", index);
			goto fail;
		}
		if (!w || !w->em_cb_func.reserve_buf) {
			/*
			 * No reserve function of the work's own (vpd's user
			 * triggers give none): the entity's tag holds buffer 0
			 * in ms, as the vendor's em does (a decoder's reference
			 * picture shows owner 0x120 there: lib + dec), so the
			 * caller giving its block back (hd_common_mem_release_
			 * block) does not hand it out again while the entity
			 * still reads it. A buffer ms does not hold (the
			 * caller's own memory) or already holds under this tag
			 * stays the caller's, as before.
			 */
			if (h->buf_info.buf[0].addr_pa &&
			    !ms_check_user_buffer((void *)(unsigned long)h->buf_info.buf[0].addr_pa,
						  h->buf_info.buf[0].ddr_id) &&
			    ms_reserve_buffer((void *)(unsigned long)h->buf_info.buf[0].addr_pa,
					      (enum MS_TAG)h->bitmap, h->buf_info.buf[0].ddr_id, h->fd) >= 0) {
				h->index = 1;
				h->ms_reserve = 1;
			} else {
				h->bypass = 1;
				return h;
			}
		} else {
			h->index = 0;
			h->free_buf = w->em_cb_func.free_buf;
			if (w->em_cb_func.reserve_buf(h->buf_info.buf[0].addr_pa,
						      h->buf_info.buf[0].ddr_id, h->fd) < 0) {
				em_err("Error! user reserve function failed, fd(%x) value!\n", h->fd);
				goto fail;
			}
			h->user_reserve = 1;
		}
	} else {
		if (!em_buf_ops.buffer_reserve_func) {
			em_err("Error buffer_reserve_func\n");
			goto fail;
		}
		ret = em_buf_ops.buffer_reserve_func(job, index, dir, h->bitmap);
		if (ret < 0) {
			em_err("buffer_reserve_func failed (%d), fd 0x%x jid(%u)\n", ret, job->fd,
			       job->id);
			goto fail;
		}
	}
	spin_lock_irqsave(&em_buf_lock, flags);
	list_add_tail(&h->list, &em_buf_handles);
	spin_unlock_irqrestore(&em_buf_lock, flags);
	em_log(1, "reserve_buf %s 0x%p fd 0x%x jid(%d) pa(0x%x)\n", dir ? "OUT" : "IN", h,
	       job->fd, job->id, h->pa);
	return h;
fail:
	ms_cache_free(em_cache.buf_handle, h);
	return NULL;
}

void *video_reserve_buffer(struct video_entity_job_t *job, int dir)
{
	return reserve(job, dir, 0);
}
EXPORT_SYMBOL(video_reserve_buffer);

void *video_reserve_buffer_with_buf_index(struct video_entity_job_t *job, int dir, int buf_index)
{
	if (buf_index < 0 || buf_index > 1) {
		em_err("video_reserve_buffer_with_buf_index, wrong argument!\n");
		return NULL;
	}
	return reserve(job, dir, buf_index + 1);
}
EXPORT_SYMBOL(video_reserve_buffer_with_buf_index);

int video_free_buffer(void *rev_handle)
{
	struct em_buf_handle *h = rev_handle;
	int ret;

	if (!h) {
		em_err("Error to input reserve handle failed!\n");
		return -1;
	}
	if (h->magic != EM_BUF_MAGIC) {
		em_err("Error magic number, handle(0x%p)\n", h);
		return -1;
	}
	if (!h->in_use) {
		em_err("Double free bufinfo(0x%p) addr_pa(0x%x) error\n", h, h->pa);
		return -1;
	}
	h->in_use = 0;
	if (h->bypass) {
		handle_unlink(h);	/* never listed; harmless */
		h->magic = 0;
		ms_cache_free(em_cache.buf_handle, h);
		return 0;
	}
	if (h->ms_reserve) {
		ret = ms_release_buffer((void *)(unsigned long)h->buf_info.buf[0].addr_pa,
					(enum MS_TAG)h->bitmap, h->buf_info.buf[0].ddr_id);
		ret = ret < 0 ? ret : 0;
	} else if (h->user_reserve) {
		if (!h->free_buf) {
			em_err("Call user_free_buf, but it is NULL. jid(%u)\n", h->jid);
			ret = -1;
		} else {
			ret = h->free_buf(h->buf_info.buf[0].addr_pa, h->buf_info.buf[0].ddr_id);
		}
	} else if (!em_buf_ops.buffer_free_func) {
		em_err("Error buffer_free_func\n");
		ret = -1;
	} else {
		ret = em_buf_ops.buffer_free_func(&h->buf_info, h->index, h->bitmap);
	}
	em_log(1, "free_buf 0x%p pa(0x%x) ret %d\n", h, h->pa, ret);
	if (ret) {
		/* as the vendor: the handle stays listed (for /proc) and is not reused */
		printm("EM", "Error! buffer_free_func failed! (ret = %d)\n", ret);
		return ret;
	}
	handle_unlink(h);
	h->magic = 0;
	ms_cache_free(em_cache.buf_handle, h);
	return 0;
}
EXPORT_SYMBOL(video_free_buffer);

/* buffers of fd still reserved */
unsigned int em_query_buffer(unsigned int fd)
{
	struct em_buf_handle *h;
	unsigned long flags;
	unsigned int n = 0;

	spin_lock_irqsave(&em_buf_lock, flags);
	list_for_each_entry(h, &em_buf_handles, list)
		if (h->fd == fd)
			n++;
	spin_unlock_irqrestore(&em_buf_lock, flags);
	return n;
}
EXPORT_SYMBOL(em_query_buffer);

void em_buf_handles_free(void)
{
	struct em_buf_handle *h, *n;
	unsigned long flags;

	spin_lock_irqsave(&em_buf_lock, flags);
	list_for_each_entry_safe(h, n, &em_buf_handles, list) {
		list_del(&h->list);
		ms_cache_free(em_cache.buf_handle, h);
	}
	spin_unlock_irqrestore(&em_buf_lock, flags);
}

/* exported by the vendor module, which ran them from its init and exit */
int em_function_init(void)
{
	return 0;
}
EXPORT_SYMBOL(em_function_init);

void em_function_cleanup(void)
{
}
EXPORT_SYMBOL(em_function_cleanup);

int em_job_init(void)
{
	tasklet_setup(&cb_tasklet, cb_tasklet_fn);
	pj_task = kthread_run(putjob_thread, NULL, "em_putjob");
	if (IS_ERR(pj_task))
		return PTR_ERR(pj_task);
	cb_task = kthread_run(callback_thread, NULL, "em_callback");
	if (IS_ERR(cb_task)) {
		kthread_stop(pj_task);
		return PTR_ERR(cb_task);
	}
	return 0;
}

void em_job_exit(void)
{
	kthread_stop(pj_task);
	kthread_stop(cb_task);
	tasklet_kill(&cb_tasklet);
}
