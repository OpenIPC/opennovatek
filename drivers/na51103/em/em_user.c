// SPDX-License-Identifier: GPL-2.0
/*
 * open_em: user (trigger) jobs, em_user_putjob().
 *
 * Each struct video_user_work_t of the group (->next) becomes one job of a
 * chain: its named parameters become the job's input properties (and are
 * stored as the fd's properties of the group's version), its addresses
 * the job's buffers. The chain goes to the entity at once (PRIORITY_FORCE).
 * With an em_cb_func.callback_job the call returns and the callback gets
 * the head work when the entity is done; without, em_user_putjob() waits
 * up to 3 s. Either way the results are written into each work's
 * out_param and em frees the jobs.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <kflow_common/ms.h>
#include "em_int.h"

#define USER_TIMEOUT_MS		3000
#define USER_STOP_DELAY_MS	100
#define EM_JOB_ORPHAN		1	/* root->reserved[0]: the waiter gave up */
#define EM_JOB_AUTO_FD		1	/* root->reserved[1]: em allocated the fd, frees it at the end */

static DECLARE_WAIT_QUEUE_HEAD(user_wait);
static DEFINE_SPINLOCK(user_lock);
static atomic_t job_serial = ATOMIC_INIT(0);
static DEFINE_SPINLOCK(ver_lock);
static unsigned int user_ver = 0xffff0000;	/* user versions: 0xffff0001.. */

static unsigned int next_version(void)
{
	unsigned long flags;
	unsigned int v;

	spin_lock_irqsave(&ver_lock, flags);
	user_ver = user_ver == 0xffffffff ? 0xffff0001 : user_ver + 1;
	v = user_ver;
	spin_unlock_irqrestore(&ver_lock, flags);
	return v;
}

static void job_free(struct video_entity_job_t *j)
{
	if (j->in_prop.p)
		ms_cache_free(em_cache.in_prop, j->in_prop.p);
	if (j->out_prop.p)
		ms_cache_free(em_cache.out_prop, j->out_prop.p);
	if (j->out_buf.buf[0].buf_prop.p)
		ms_cache_free(em_cache.buf_prop, j->out_buf.buf[0].buf_prop.p);
	ms_cache_free(em_cache.job, j);
}

/* frees a chain, dropping the property versions it stored */
void em_user_free_jobs(struct video_entity_job_t *job)
{
	while (job) {
		struct video_entity_job_t *next = job->next_job;

		if (job->ver)
			em_destroy_property(job->fd, job->ver);
		job_free(job);
		job = next;
	}
}

/* results into the works, then frees the chain; the status of its last job, or -1 */
static int user_execute(struct video_entity_job_t *root)
{
	struct video_entity_job_t *j;
	int status = JOB_STATUS_FAIL, overflow = 0;

	for (j = root; j; j = j->next_job) {
		struct video_user_work_t *w = j->em_user_priv;

		status = j->status;
		if (!w)
			continue;
		w->root_time = j->root_time;
		if (em_user_fill_out(w, j) < 0) {
			em_err("Over max array size. fd(%#x) max(%d)\n", j->fd, MAX_PROCESS_PROPERTIES);
			overflow = 1;
		}
	}
	em_user_free_jobs(root);
	return overflow ? -1 : status;
}

static struct video_entity_job_t *prepare_job(struct video_user_work_t *w,
					      struct video_entity_job_t *prev)
{
	struct video_entity_job_t *job;
	struct video_entity_t *e;
	struct em_container *c;
	void *extra = NULL;
	int unknown, n;

	job = ms_cache_alloc(em_cache.job, sizeof(*job));
	if (!job) {
		em_err("Error job allocation\n");
		return NULL;
	}
	memset(job, 0, sizeof(*job));
	job->in_prop.p = ms_cache_alloc(em_cache.in_prop, EM_IN_PROP_BYTES);
	job->out_prop.p = ms_cache_alloc(em_cache.out_prop, EM_PROP_BYTES);
	job->out_buf.buf[0].buf_prop.p = ms_cache_alloc(em_cache.buf_prop, EM_PROP_BYTES);
	if (!job->in_prop.p || !job->out_prop.p || !job->out_buf.buf[0].buf_prop.p) {
		em_err("Error user property allocation\n");
		goto fail;
	}
	job->in_prop.max_p_num = MAX_PROCESS_PROPERTIES;
	job->out_prop.max_p_num = MAX_PROCESS_PROPERTIES;
	em_props_end(&job->out_prop, 0);
	if (w->extra_in_data.p_data) {
		if (w->extra_in_data.data_size < 0 ||
		    w->extra_in_data.data_size >= EM_MAX_EXTRA_DATA) {
			em_err("em_prepare_job: error encode param size %d (max %d)\n",
			       w->extra_in_data.data_size, EM_MAX_EXTRA_DATA);
			goto fail;
		}
		extra = (char *)job->in_prop.p + EM_EXTRA_OFFSET;
		memcpy(extra, w->extra_in_data.p_data, w->extra_in_data.data_size);
	}
	n = em_user_build_job(w, job, extra, &unknown);
	if (unknown)
		em_err("fd 0x%x: %d unknown property name(s) skipped\n", w->fd, unknown);
	if (n < 0) {
		em_err("em_prepare_job: error to prepare user job property (0x%x)\n", w->type);
		goto fail;
	}
	e = em_entity_by_fd(w->fd);
	c = e ? em_container_get(e, w->fd, true) : NULL;
	if (!c) {
		em_err("em_prepare_job: no entity/container for fd 0x%x\n", w->fd);
		goto fail;
	}
	c->cb = w->em_cb_func;	/* informational: completion uses the work's own */

	/*
	 * one version per work (the vendor shared one per group): two works of
	 * a group on the same fd would otherwise read each other's properties
	 */
	job->id = atomic_inc_return(&job_serial);
	job->ver = next_version();
	job->fd = w->fd;
	job->priority = PRIORITY_FORCE;
	job->root_time = get_jiffies_64();
	job->callback = em_user_callback;
	job->is_trigger_mode = 1;
	job->em_user_priv = w;
	if (em_set_property(w->fd, job->ver, &job->in_prop) < 0) {
		job->ver = 0;
		goto fail;
	}
	w->first_job = job;
	if (prev)
		prev->next_job = job;
	em_log(1, "em_prepare_job fd 0x%x jid(%u) ver(%u)\n", job->fd, job->id, job->ver);
	return job;
fail:
	job_free(job);
	return NULL;
}

int em_user_putjob(struct video_user_work_t *user_work)
{
	struct video_entity_job_t *root = NULL, *prev = NULL;
	struct video_user_work_t *w;
	unsigned int fd = 0;
	bool auto_fd = false, async;
	unsigned long flags;
	int need_stop, status;
	long left;

	if (!user_work)
		return -1;
	if (user_work->chip > 3) {
		em_err("Error type(0x%x) chip %d\n", user_work->type, user_work->chip);
		return -1;
	}
	if (!user_work->fd) {
		if (user_work->engine == (unsigned int)ALLOC_AUTO) {
			em_err("Error to auto allcate fd, type(0x%x) chip %d\n", user_work->type,
			       user_work->chip);
			return -1;
		}
		user_work->fd = em_alloc_fd(user_work->type, user_work->chip, user_work->engine,
					    user_work->minor);
		if (!user_work->fd) {
			printm("EM", "Error allocate type(0x%x) chip(%d) engine(%d) minor(%d)\n",
			       user_work->type, user_work->chip, user_work->engine, user_work->minor);
			return -1;
		}
		auto_fd = true;
	} else if (user_work->engine != (unsigned int)ALLOC_AUTO) {
		em_err("Error, em_user_putjob fd(0x%x) engine(%d)\n", user_work->fd,
		       user_work->engine);
		return -1;
	}
	need_stop = user_work->need_stop;
	async = user_work->em_cb_func.callback_job != NULL;

	for (w = user_work; w; w = w->next) {
		struct video_entity_job_t *job;

		if (!w->fd)
			w->fd = fd;
		job = prepare_job(w, prev);
		if (!job) {
			em_user_free_jobs(root);
			goto fail;
		}
		if (!root)
			root = job;
		prev = job;
		fd = w->fd;
	}
	if (need_stop != 0 && need_stop != 3)
		em_err("Not support for need_stop=%d, fd(%#x)\n", need_stop, fd);

	em_log(1, " em_user_putjob fd(0x%x) jid(%u) ver(%u)\n", fd, root->id, root->ver);
	if (auto_fd)
		root->reserved[1] = EM_JOB_AUTO_FD;
	if (em_putjob(root) < 0) {
		em_user_free_jobs(root);
		goto fail;
	}
	if (need_stop == 3) {
		msleep(USER_STOP_DELAY_MS);
		em_stopjob(fd);
	}
	if (async) {
		/* em_user_callback() frees the fd once the chain is done */
		return 0;
	}

	left = wait_event_timeout(user_wait, READ_ONCE(root->internal_flags) & FLAGS_USER_DONE,
				  msecs_to_jiffies(USER_TIMEOUT_MS));
	if (!left) {
		spin_lock_irqsave(&user_lock, flags);
		if (!(root->internal_flags & FLAGS_USER_DONE)) {
			/*
			 * em_user_callback() frees the chain if it ever comes; the
			 * works are the caller's again, so the jobs forget them
			 */
			root->reserved[0] = EM_JOB_ORPHAN;
			for (prev = root; prev; prev = prev->next_job)
				prev->em_user_priv = NULL;
			spin_unlock_irqrestore(&user_lock, flags);
			em_err("Error em_user_putjob fd(0x%x) putjob not response! timeout(%d)\n",
			       fd, USER_TIMEOUT_MS);
			/* the entity may still use the fd: the chain keeps it (reserved[1]) */
			return -1;
		}
		spin_unlock_irqrestore(&user_lock, flags);
	}
	status = user_execute(root);
	if (auto_fd)
		em_free_fd(fd);
	if (status == JOB_STATUS_FAIL) {
		printm("EM", "user_job_sts:JOB_STATUS_FAIL!\n");
		return -1;
	}
	return 0;
fail:
	if (auto_fd)
		em_free_fd(user_work->fd);
	return -1;
}
EXPORT_SYMBOL(em_user_putjob);

/* job->callback of user jobs: the entity is done with the chain (any context) */
int em_user_callback(void *p)
{
	struct video_entity_job_t *root = p, *j;
	int (*cb)(int status, void *user_work);
	struct video_user_work_t *w;
	unsigned long flags;
	unsigned int fd;
	bool auto_fd;
	int status;

	if (!root || !root->entity || !root->container) {
		em_err("em_user_callback: bad job %p\n", root);
		return 0;
	}
	if (!(root->internal_flags & FLAGS_ROOTJOB)) {
		em_err("invalid em_user_callback job, %s jid(%u) not root job\n",
		       ((struct video_entity_t *)root->entity)->name, root->id);
		return 0;
	}
	for (j = root; j; j = j->next_job) {
		struct em_container *c = j->container;

		if (!(j->internal_flags & FLAGS_PUTJOB)) {
			em_err("invalid em_user_callback job, maybe jid(%u)\n", j->id);
			return 0;
		}
		em_log(1, "em_user_callback fd 0x%x ver(%u) jid(%u) st(%d)\n", j->fd, j->ver, j->id,
		       j->status);
		spin_lock_irqsave(&em_stat_lock, flags);
		if (j->status == JOB_STATUS_FAIL)
			c->fail_count++;
		c->put_job_count--;
		if (c->last_put == j)
			c->last_put = NULL;
		spin_unlock_irqrestore(&em_stat_lock, flags);
	}

	/* the submission's own callback, not the fd's latest one */
	w = root->em_user_priv;
	cb = w ? w->em_cb_func.callback_job : NULL;
	fd = root->fd;
	auto_fd = root->reserved[1] == EM_JOB_AUTO_FD;
	if (cb) {
		/*
		 * The vendor called each job's fd callback after freeing the jobs;
		 * here the head work's callback runs once, for the whole group
		 * (usr_proc frees the group in it).
		 */
		status = user_execute(root);
		if (auto_fd)
			em_free_fd(fd);
		cb(status, w);
		return 0;
	}
	spin_lock_irqsave(&user_lock, flags);
	if (root->reserved[0] == EM_JOB_ORPHAN) {
		spin_unlock_irqrestore(&user_lock, flags);
		user_execute(root);
		if (auto_fd)
			em_free_fd(fd);
		return 0;
	}
	root->internal_flags |= FLAGS_USER_DONE;
	spin_unlock_irqrestore(&user_lock, flags);
	wake_up(&user_wait);
	return 0;
}
