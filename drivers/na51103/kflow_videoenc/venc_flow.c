// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videoenc: the job flow both engines share.
 *
 * em hands a job to the entity's putjob (atomic context, em's lock held):
 * it is queued and the work item kicked. The work item, in process
 * context, takes the first queued job whose channel has nothing with the
 * hardware (one job a channel at a time, as the vendor), sets the channel
 * up from the job's properties and triggers kdrv. kdrv's completion (any
 * context) writes the job's output properties, runs em's postprocess and
 * the job's callback, frees the channel and kicks the work item again.
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <kwrap/cpu.h>
#include <comm/log.h>
#include "venc_int.h"

struct workqueue_struct *venc_wq;

struct venc_chn *venc_chn_of(struct venc_engine *e, unsigned int fd)
{
	unsigned int chip = EM_FD_CHIP(fd), minor = EM_FD_MINOR(fd);

	if (chip >= e->max_chip || minor >= e->max_chn) {
		venc_err(e, "Exceed max chn_data array. chip(%u) chn(%u)\n", chip, minor);
		return NULL;
	}
	return &e->chns[chip * e->max_chn + minor];
}

/* channel open / close, under cfg_lock */
int venc_chn_open(struct venc_chn *c, unsigned int fd)
{
	struct venc_engine *e = c->eng;
	int r;

	if (c->opened) {
		if (c->fd == fd)
			return 0;
		venc_log(e, 1, "chn(%u): reopen, fd(%#x) -> fd(%#x)\n", c->minor, c->fd, fd);
		venc_chn_close(c);
	}
	c->fd = fd;
	r = e->open(c);
	if (r < 0) {
		venc_err(e, "chn(%u): open fd(%#x) failed (%d)\n", c->minor, fd, r);
		return r;
	}
	c->opened = 1;
	c->inited = 0;
	c->warned = 0;
	memset(&c->cfg, 0, sizeof(c->cfg));
	memset(&c->jin, 0, sizeof(c->jin));
	c->jrc_set = 0;
	venc_log(e, 1, "chn(%u): open, fd(%#x), id(%d)\n", c->minor, fd, c->kdrv_id);
	return 0;
}

void venc_chn_close(struct venc_chn *c)
{
	struct venc_engine *e = c->eng;
	int i;

	if (!c->opened)
		return;
	/* the hardware may still have a job of the channel: wait for it */
	for (i = 0; i < 200 && READ_ONCE(c->busy); i++)
		msleep(10);
	if (READ_ONCE(c->busy))
		venc_err(e, "chn(%u): closing with a job still running\n", c->minor);
	e->close(c);
	venc_log(e, 1, "chn(%u): close, fd(%#x), id(%d)\n", c->minor, c->fd, c->kdrv_id);
	c->opened = 0;
	c->inited = 0;
}

/* the end of a job, from any context; ok: the hardware coded it */
void venc_job_done(struct venc_job *j, int ok)
{
	struct venc_chn *c = j->chn;
	struct venc_engine *e = c->eng;
	struct video_entity_job_t *job = j->job;
	unsigned long flags;

	if (j->preprocessed)
		video_postprocess(job, (void *)j->post_param);
	job->status = ok ? JOB_STATUS_FINISH : JOB_STATUS_FAIL;
	if (ok)
		c->done++;
	else
		c->failed++;
	j->state = VJ_DONE;
	venc_log(e, 1, "chn(%u): callback, jid(%u) st(%d)\n", c->minor, job->id, job->status);

	spin_lock_irqsave(&e->lock, flags);
	list_del_init(&j->node);
	if (j->on_hw)
		c->busy = 0;
	spin_unlock_irqrestore(&e->lock, flags);

	job->callback(job);
	j->magic = 0;
	kfree(j);
	queue_work(venc_wq, &e->work);
}

/* putjob: em's ops lock held, interrupts off */
static int venc_putjob(void *p)
{
	struct video_entity_job_t *job = p;
	struct venc_engine *e = container_of(((struct video_entity_t *)job->entity)->ops,
					     struct venc_engine, ops);
	struct venc_chn *c = venc_chn_of(e, job->fd);
	struct venc_job *j;
	unsigned long flags;

	j = c ? kzalloc(sizeof(*j), GFP_ATOMIC) : NULL;
	if (!j) {
		venc_err(e, "can not allocate job item job %u\n", job->id);
		job->status = JOB_STATUS_FAIL;
		job->callback(job);
		return 0;
	}
	INIT_LIST_HEAD(&j->node);
	j->magic = VENC_JOB_MAGIC;
	j->job = job;
	j->chn = c;
	j->state = VJ_QUEUED;
	c->jobs++;
	c->last_job_id = job->id;
	venc_log(e, 1, "chn(%u): putjob jid(%u)\n", c->minor, job->id);

	spin_lock_irqsave(&e->lock, flags);
	list_add_tail(&j->node, &e->queue);
	spin_unlock_irqrestore(&e->lock, flags);
	queue_work(venc_wq, &e->work);
	return 0;
}

/* the first queued job whose channel is free, taken off the queue */
static struct venc_job *next_job(struct venc_engine *e)
{
	struct venc_job *j, *found = NULL;
	unsigned long flags;

	spin_lock_irqsave(&e->lock, flags);
	list_for_each_entry(j, &e->queue, node) {
		if (!j->chn->busy) {
			found = j;
			list_move_tail(&j->node, &e->active);
			j->chn->busy = 1;
			j->on_hw = 1;
			j->state = VJ_PREPARE;
			break;
		}
	}
	spin_unlock_irqrestore(&e->lock, flags);
	return found;
}

static void venc_work(struct work_struct *w)
{
	struct venc_engine *e = container_of(w, struct venc_engine, work);
	struct venc_job *j;

	while ((j = next_job(e))) {
		struct venc_chn *c = j->chn;
		int r;

		mutex_lock(&e->cfg_lock);
		if (c->stopping)
			r = -EINTR;
		else
			r = venc_chn_open(c, j->job->fd);
		if (!r)
			r = e->start(j);
		mutex_unlock(&e->cfg_lock);
		/* on success the hardware owns the job: kdrv calls back */
		if (r < 0)
			venc_job_done(j, 0);
	}
}

/*
 * stop: em's flow for fd ends. Jobs still queued fail at once; the
 * hardware is told to stop (a job with it completes through kdrv).
 */
int venc_stop_fd(struct venc_engine *e, unsigned int fd)
{
	struct venc_chn *c = venc_chn_of(e, fd);
	struct venc_job *j, *t;
	unsigned long flags;
	LIST_HEAD(gone);

	if (!c)
		return -1;
	spin_lock_irqsave(&e->lock, flags);
	list_for_each_entry_safe(j, t, &e->queue, node)
		if (j->chn == c)
			list_move_tail(&j->node, &gone);
	spin_unlock_irqrestore(&e->lock, flags);
	list_for_each_entry_safe(j, t, &gone, node)
		venc_job_done(j, 0);
	venc_log(e, 1, "chn(%u): call stop\n", c->minor);
	if (c->opened && e->stop)
		e->stop(c);
	return 0;
}

int venc_engine_init(struct venc_engine *e, int type, const char *entity_name)
{
	unsigned int i, n = e->max_chip * e->max_chn;

	spin_lock_init(&e->lock);
	mutex_init(&e->cfg_lock);
	INIT_LIST_HEAD(&e->queue);
	INIT_LIST_HEAD(&e->active);
	INIT_WORK(&e->work, venc_work);
	e->chns = kcalloc(n, sizeof(*e->chns), GFP_KERNEL);
	if (!e->chns)
		return -ENOMEM;
	for (i = 0; i < n; i++) {
		e->chns[i].eng = e;
		e->chns[i].chip = i / e->max_chn;
		e->chns[i].minor = i % e->max_chn;
		e->chns[i].kdrv_id = -1;
	}
	memset(&e->entity, 0, sizeof(e->entity));
	e->entity.type = type;
	strscpy(e->entity.name, entity_name, sizeof(e->entity.name));
	e->entity.chips = e->max_chip;
	e->entity.engines = 1;
	e->entity.minors = e->max_chn;
	e->ops.putjob = venc_putjob;
	e->entity.ops = &e->ops;
	return 0;
}

void venc_engine_exit(struct venc_engine *e)
{
	kfree(e->chns);
	e->chns = NULL;
}
