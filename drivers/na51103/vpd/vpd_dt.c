// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: the "datain" and "dataout" em entities (TYPE_DATAIN 0x70,
 * TYPE_DATAOUT 0x71) that vpd registers, and the dt_* interface to them.
 *
 * A dataout ends a graph (an encoder's bitstream, an audio grab's frames,
 * raw captured pictures): each job em puts is held, per fd, until user
 * space copies it out (VPD_GET_COPY_MULTI_DOUT through dt_get/dt_put) or
 * it waits too long (dataout_video_timeout_ms / dataout_au_timeout_ms),
 * when it is failed; after a dropped video frame the dataout passes no
 * more P frames until an I frame and asks the encoder for one.
 *
 * A datain starts a graph (bitstreams for a decoder, audio for a render):
 * each job em puts is held until user space writes into its output buffer
 * (VPD_PUT_COPY_MULTI_DIN): the buffer is prepared (video_preprocess), the
 * user data copied in, bitstream_size and the timestamp set as output
 * properties, then video_postprocess and the job completes.
 *
 * em calls putjob and stop with its lock held: completions from there go
 * through a work item.
 */
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/export.h>
#include <linux/wait.h>
#include <linux/workqueue.h>
#include <kwrap/cpu.h>
#include <nvt_drv_sys.h>
#include "vpd_int.h"

#define DT_WAITING	1
#define DT_TAKEN	3

struct dt_job {
	struct list_head node;
	struct video_entity_job_t *job;
	unsigned int fd;
	unsigned int id;		/* handle given to user space (vpd_dout_bs_t.priv) */
	int state;
	unsigned long put_jiffies;
	struct vpd_dout_info info;	/* dataout */
	unsigned int new_bs;
	void __iomem *map[2];		/* ioremapped buffers, if any */
};

static LIST_HEAD(dt_jobs);
static DEFINE_SPINLOCK(dt_lock);
static unsigned int dt_next_id = 1;

/*
 * Waiting for jobs to arrive: a waiter sleeps on the queue of what it
 * waits for and wakes when that queue's count of arrivals moves (or its
 * own time-out passes). VPD_DTQ_ANY counts every arrival, VPD_DTQ_IN /
 * VPD_DTQ_OUT the datain / dataout ones, and VPD_DTQ_FD(fd) those of the
 * fds hashed with fd. A bitstream put for one channel thus no longer
 * wakes the threads putting for the others on every job anywhere (the
 * 64-bit NBD App has one per camera, and an audio grab at 50 jobs/s).
 */
#define DTQ_FDS		16
struct dt_waitq {
	wait_queue_head_t wq;
	atomic_t gen;
};
static struct dt_waitq dtq[VPD_DTQ_FD0 + DTQ_FDS];

void vpd_dt_waitq_init(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(dtq); i++) {
		init_waitqueue_head(&dtq[i].wq);
		atomic_set(&dtq[i].gen, 0);
	}
}

int vpd_dtq_fd(unsigned int fd)
{
	return VPD_DTQ_FD0 + (fd ^ (fd >> 12) ^ (fd >> 24)) % DTQ_FDS;
}

unsigned int vpd_dtq_gen(int q)
{
	return atomic_read(&dtq[q].gen);
}

wait_queue_head_t *vpd_dtq_wq(int q)
{
	return &dtq[q].wq;
}

static void dtq_bump(int q)
{
	atomic_inc(&dtq[q].gen);
	wake_up_interruptible(&dtq[q].wq);
}

/*
 * jobs of fds[0..n) arrived (datain jobs when in); n < 0: a chain longer
 * than the fds noted, every fd queue is bumped
 */
static void dt_arrived(const unsigned int *fds, int n, bool in)
{
	int i, j;

	if (n < 0) {
		for (i = VPD_DTQ_FD0; i < ARRAY_SIZE(dtq); i++)
			dtq_bump(i);
		n = 0;
	}
	for (i = 0; i < n; i++) {
		for (j = 0; j < i && fds[j] != fds[i]; j++)
			;
		if (j == i)
			dtq_bump(vpd_dtq_fd(fds[i]));
	}
	dtq_bump(in ? VPD_DTQ_IN : VPD_DTQ_OUT);
	dtq_bump(VPD_DTQ_ANY);
}

/* per dataout channel: settings seen, flags of dropped bitstreams, waiting for an I frame */
struct dout_chan {
	unsigned int fd;
	struct vpd_dout_last last;
	unsigned int pending_new_bs;
	int wait_i;
	unsigned int jobs, dropped;
};
#define DT_MAX_CHAN	64
static struct dout_chan chans[DT_MAX_CHAN];
static unsigned int dt_counts[2], dt_dropped;

static struct dout_chan *chan(unsigned int fd)
{
	int i, free = -1;

	for (i = 0; i < DT_MAX_CHAN; i++) {
		if (chans[i].fd == fd)
			return &chans[i];
		if (!chans[i].fd && free < 0)
			free = i;
	}
	if (free < 0)
		return NULL;
	memset(&chans[free], 0, sizeof(chans[free]));
	chans[free].fd = fd;
	return &chans[free];
}

static void finish(struct video_entity_job_t *job, int status)
{
	job->status = status;
	if (job->callback)
		job->callback(job);
}

/* ---- deferred failures (from em's locked context) ---- */

static LIST_HEAD(dt_failed);
static void dt_fail_fn(struct work_struct *w);
static DECLARE_WORK(dt_fail_work, dt_fail_fn);

static void unmap(struct dt_job *j)
{
	int i;

	for (i = 0; i < 2; i++)
		if (j->map[i]) {
			iounmap(j->map[i]);
			j->map[i] = NULL;
		}
}

/* dt_lock held: j leaves the waiting list and is failed later */
static void fail_locked(struct dt_job *j)
{
	struct dout_chan *c = EM_FD_TYPE(j->fd) == TYPE_DATAOUT ? chan(j->fd) : NULL;

	if (c) {
		c->pending_new_bs |= j->new_bs;	/* reported with the next one */
		c->dropped++;
	}
	dt_dropped++;
	list_move_tail(&j->node, &dt_failed);
}

/* the failure work, when there is something for it (not on every job) */
static void dt_fail_kick(void)
{
	if (!list_empty_careful(&dt_failed))
		schedule_work(&dt_fail_work);
}

static void dt_fail_fn(struct work_struct *w)
{
	struct dt_job *j;
	unsigned long flags;

	for (;;) {
		spin_lock_irqsave(&dt_lock, flags);
		j = list_first_entry_or_null(&dt_failed, struct dt_job, node);
		if (j)
			list_del(&j->node);
		spin_unlock_irqrestore(&dt_lock, flags);
		if (!j)
			break;
		unmap(j);
		finish(j->job, JOB_STATUS_FAIL);
		kfree(j);
	}
}

/* ---- putjob ---- */

#define DT_ARRIVED_MAX	8	/* fds woken one by one; a longer chain wakes every fd queue */

static int dataout_putjob(void *data)
{
	struct video_entity_job_t *job = data, *next;
	unsigned int fds[DT_ARRIVED_MAX];
	unsigned long flags;
	int fail = 0, n = 0;

	for (; job; job = next) {
		struct dt_job *j = kzalloc(sizeof(*j), GFP_ATOMIC);
		struct dout_chan *c;

		next = job->next_job;
		if (!j) {
			fail = 1;	/* lost: gs sees the job never complete */
			continue;
		}
		if (n >= 0 && n < DT_ARRIVED_MAX)
			fds[n++] = job->fd;
		else
			n = -1;
		j->job = job;
		j->fd = job->fd;
		j->state = DT_WAITING;
		j->put_jiffies = jiffies;
		vpd_dout_parse(job->in_prop.p, job->in_prop.max_p_num, &j->info);
		spin_lock_irqsave(&dt_lock, flags);
		j->id = dt_next_id++;
		dt_counts[1]++;
		c = chan(j->fd);
		if (c) {
			c->jobs++;
			j->new_bs = vpd_dout_changes(&j->info, &c->last);
		}
		list_add_tail(&j->node, &dt_jobs);
		/* after a drop: only an I frame (or raw data) gets through */
		if (c && c->wait_i && j->info.slice_type != 5) {
			if (j->info.slice_type == 2 || j->info.slice_type == 6)
				c->wait_i = 0;
			else
				fail_locked(j);
		}
		spin_unlock_irqrestore(&dt_lock, flags);
	}
	if (fail)
		vpd_err("dataout: out of memory, a job is lost\n");
	dt_fail_kick();
	dt_arrived(fds, n, false);
	return 0;
}

static int datain_putjob(void *data)
{
	struct video_entity_job_t *job = data, *next;
	unsigned int fds[DT_ARRIVED_MAX];
	unsigned long flags;
	int n = 0;

	for (; job; job = next) {
		struct dt_job *j = kzalloc(sizeof(*j), GFP_ATOMIC);

		next = job->next_job;
		if (!j)
			continue;
		if (n >= 0 && n < DT_ARRIVED_MAX)
			fds[n++] = job->fd;
		else
			n = -1;
		j->job = job;
		j->fd = job->fd;
		j->state = DT_WAITING;
		j->put_jiffies = jiffies;
		spin_lock_irqsave(&dt_lock, flags);
		j->id = dt_next_id++;
		dt_counts[0]++;
		list_add_tail(&j->node, &dt_jobs);
		spin_unlock_irqrestore(&dt_lock, flags);
	}
	dt_arrived(fds, n, true);
	return 0;
}

static int dt_stop(unsigned int fd)
{
	struct dt_job *j, *n;
	unsigned long flags;

	spin_lock_irqsave(&dt_lock, flags);
	list_for_each_entry_safe(j, n, &dt_jobs, node)
		if (j->fd == fd && j->state == DT_WAITING)
			fail_locked(j);
	spin_unlock_irqrestore(&dt_lock, flags);
	dt_fail_kick();
	return 0;
}

static struct video_entity_ops_t datain_ops = { .putjob = datain_putjob, .stop = dt_stop };
static struct video_entity_ops_t dataout_ops = { .putjob = dataout_putjob, .stop = dt_stop };
static struct video_entity_t datain_entity = {
	.type = TYPE_DATAIN, .name = "datain", .ops = &datain_ops,
};
static struct video_entity_t dataout_entity = {
	.type = TYPE_DATAOUT, .name = "dataout", .ops = &dataout_ops,
};
static int registered[2];

/* ---- timeouts ---- */

static void dt_timeout_fn(struct work_struct *w);
static DECLARE_DELAYED_WORK(dt_timeout_work, dt_timeout_fn);
#define DT_TIMEOUT_PERIOD_MS	100

static void dt_timeout_fn(struct work_struct *w)
{
	struct dt_job *j, *n;
	unsigned int ask_key[8];
	int nkey = 0, i;
	unsigned long flags;

	spin_lock_irqsave(&dt_lock, flags);
	list_for_each_entry_safe(j, n, &dt_jobs, node) {
		unsigned int tmo;
		struct dout_chan *c;

		if (j->state != DT_WAITING || EM_FD_TYPE(j->fd) != TYPE_DATAOUT)
			continue;
		tmo = j->info.slice_type == 5 ? dataout_au_timeout_ms : dataout_video_timeout_ms;
		if (time_before(jiffies, j->put_jiffies + msecs_to_jiffies(tmo)))
			continue;
		c = chan(j->fd);
		if (c && j->info.slice_type >= 0 && j->info.slice_type <= 2) {
			/* a lost video frame: wait for and ask for an I frame */
			c->wait_i = 1;
			if (nkey < (int)ARRAY_SIZE(ask_key))
				ask_key[nkey++] = j->fd;
		}
		fail_locked(j);
	}
	spin_unlock_irqrestore(&dt_lock, flags);
	dt_fail_kick();
	for (i = 0; i < nkey; i++) {
		unsigned int up = 0;

		if (gs_query_entity_fd(ask_key[i], UPPER_STREAM, &up, 1) > 0 && up)
			em_signal(up, SIG_FORCE_KEYFRAME, NULL);
	}
	if (registered[1])
		schedule_delayed_work(&dt_timeout_work, msecs_to_jiffies(DT_TIMEOUT_PERIOD_MS));
}

/* ---- dt_* ---- */

int dt_init(enum dt_type_tag t)
{
	struct video_entity_t *e;
	int i, ret;

	if (t == DT_DATAIN_TYPE) {
		e = &datain_entity;
		e->engines = datain_engines;
		e->minors = datain_minors;
		i = 0;
	} else if (t == DT_DATAOUT_TYPE) {
		e = &dataout_entity;
		e->engines = dataout_engines;
		e->minors = dataout_minors;
		i = 1;
	} else {
		return -1;
	}
	if (registered[i])
		return 0;
	ret = video_entity_register(e);
	if (ret < 0) {
		vpd_err("register %s to em failed (%d)\n", e->name, ret);
		return ret;
	}
	registered[i] = 1;
	if (i == 1)
		schedule_delayed_work(&dt_timeout_work, msecs_to_jiffies(DT_TIMEOUT_PERIOD_MS));
	return 0;
}
EXPORT_SYMBOL(dt_init);

void dt_deinit(enum dt_type_tag t)
{
	int i = t == DT_DATAIN_TYPE ? 0 : t == DT_DATAOUT_TYPE ? 1 : -1;
	unsigned int type = i ? TYPE_DATAOUT : TYPE_DATAIN;
	struct dt_job *j, *n;
	unsigned long flags;

	if (i < 0 || !registered[i])
		return;
	registered[i] = 0;
	if (i == 1)
		cancel_delayed_work_sync(&dt_timeout_work);
	spin_lock_irqsave(&dt_lock, flags);
	list_for_each_entry_safe(j, n, &dt_jobs, node)
		if (EM_FD_TYPE(j->fd) == type)
			fail_locked(j);
	spin_unlock_irqrestore(&dt_lock, flags);
	flush_work(&dt_fail_work);
	dt_fail_fn(NULL);
	video_entity_deregister(i ? &dataout_entity : &datain_entity);
}
EXPORT_SYMBOL(dt_deinit);

enum dt_type_tag dt_get_type(int fd)
{
	switch (EM_FD_TYPE(fd)) {
	case TYPE_DATAIN:
		return DT_DATAIN_TYPE;
	case TYPE_DATAOUT:
		return DT_DATAOUT_TYPE;
	case TYPE_DISPLAY0: case TYPE_DISPLAY1: case TYPE_DISPLAY2: case TYPE_DISPLAY3:
		return DT_DISPLAY_TYPE;
	}
	return DT_UNKNUWN_TYPE;
}
EXPORT_SYMBOL(dt_get_type);

static struct dt_job *oldest(unsigned int fd, int state)
{
	struct dt_job *j;

	list_for_each_entry(j, &dt_jobs, node)
		if (j->fd == fd && j->state == state)
			return j;
	return NULL;
}

/* jobs waiting on fd */
unsigned int dt_acquire(unsigned int fd)
{
	struct dt_job *j;
	unsigned long flags;
	unsigned int n = 0;

	spin_lock_irqsave(&dt_lock, flags);
	list_for_each_entry(j, &dt_jobs, node)
		if (j->fd == fd && j->state == DT_WAITING)
			n++;
	spin_unlock_irqrestore(&dt_lock, flags);
	return n;
}
EXPORT_SYMBOL(dt_acquire);

unsigned int dt_dequire(unsigned int fd)
{
	return 0;
}
EXPORT_SYMBOL(dt_dequire);

static unsigned int datain_size(struct video_entity_job_t *job)
{
	return job->out_buf.buf[0].size + job->out_buf.buf[1].size;
}

/*
 * The oldest waiting job of fd: dataout, its bitstream length, extra
 * (mv / second audio) length and whether it is an I frame; datain, the
 * size of its buffer. -1 (unsigned) when there is none.
 */
unsigned int dt_next_win_size(unsigned int fd, int *p_bs_len, int *p_extra_len, int *keyframe)
{
	struct dt_job *j;
	unsigned long flags;
	unsigned int ret = (unsigned int)-1;
	int bs = 0, extra = 0, key = 0;

	spin_lock_irqsave(&dt_lock, flags);
	j = oldest(fd, DT_WAITING);
	if (j && EM_FD_TYPE(fd) == TYPE_DATAOUT) {
		if (j->info.slice_type == 5) {
			bs = j->info.au_bs_len ? j->info.au_bs_len : j->info.bs_len;
			extra = j->info.bs_len;
		} else {
			bs = j->info.bs_len;
			extra = j->info.slice_type == 6 && j->info.md_offset ? 4096 : 0;
		}
		key = (j->info.slice_type & 0xf) == 2;
		ret = 0;
	} else if (j) {
		bs = datain_size(j->job);
		ret = 0;
	}
	spin_unlock_irqrestore(&dt_lock, flags);
	if (p_bs_len)
		*p_bs_len = bs;
	if (p_extra_len)
		*p_extra_len = extra;
	if (keyframe)
		*keyframe = key;
	return ret;
}
EXPORT_SYMBOL(dt_next_win_size);

/* a kernel address for a buffer: em's va, the linear map, or an ioremap */
static unsigned long kaddr(unsigned long va, unsigned int pa, unsigned int size, void __iomem **map)
{
	if (va)
		return va;
	if (!pa)
		return 0;
	if (pfn_valid(pa >> PAGE_SHIFT))
		return (unsigned long)phys_to_virt(pa);
	*map = ioremap(pa, PAGE_ALIGN(size));
	return (unsigned long)*map;
}

/* dataout timestamp: the job's timestamp_h/l, else its root time (ms) in us */
static unsigned long long dout_timestamp(struct dt_job *j)
{
	unsigned long long now, rt;

	if (j->info.has_timestamp)
		return j->info.timestamp;
	rt = j->job->root_time;
	if (!(rt >> 32)) {		/* a 32-bit ms count: take the high part from now */
		now = get_nvt_jiffies_u64();
		rt |= now & ~0xffffffffULL;
		if (rt > now + 0x7fffffffULL)
			rt -= 0x100000000ULL;
	}
	return rt * 1000;
}

/*
 * Takes the oldest waiting job of fd. dataout: binfo is a vpd_dout_bs_t,
 * filled with the bitstream's kernel/physical addresses and description;
 * datain: a vpd_din_buf_t, filled with the buffer (after the entity's
 * preprocess). 0; -1 when there is none (or a dataout's does not fit), -2
 * when a datain job's preprocess failed (no buffer: the job fails).
 */
int dt_get(unsigned int fd, void *binfo)
{
	struct dt_job *j;
	struct dout_chan *c;
	unsigned long flags;
	unsigned int new_bs = 0;

	spin_lock_irqsave(&dt_lock, flags);
	j = oldest(fd, DT_WAITING);
	if (j) {
		j->state = DT_TAKEN;
		c = EM_FD_TYPE(fd) == TYPE_DATAOUT ? chan(fd) : NULL;
		if (c) {
			new_bs = c->pending_new_bs;
			c->pending_new_bs = 0;
		}
	}
	spin_unlock_irqrestore(&dt_lock, flags);
	if (!j)
		return -1;
	if (EM_FD_TYPE(fd) == TYPE_DATAOUT) {
		struct video_bufinfo_t *b = &j->job->in_buf;
		struct vpd_dout_mem m;
		vpd_dout_bs_t *o = binfo;

		m.size = b->buf[0].size;
		m.pa = b->buf[0].addr_pa;
		m.va = kaddr(b->buf[0].addr_va, m.pa, m.size, &j->map[0]);
		m.size2 = b->buf[1].size;
		m.pa2 = m.size2 ? b->buf[1].addr_pa : 0;
		m.va2 = m.pa2 && j->info.slice_type != 5 &&
			(unsigned long long)j->info.bs_offset + j->info.bs_len > m.size ?
			kaddr(b->buf[1].addr_va, m.pa2, m.size2, &j->map[1]) : 0;
		m.ddr_id = b->buf[0].ddr_id;
		if (vpd_dout_fill(&j->info, &m, dout_timestamp(j), j->new_bs | new_bs, o) < 0 ||
		    (o->bs2_len && !o->bs2_va)) {
			/* a bitstream longer than its buffer: dropped, never copied */
			vpd_err("dataout fd %#x: bitstream %u at %u does not fit its buffer (%u + %u)\n",
				fd, j->info.bs_len, j->info.bs_offset, m.size, m.size2);
			memset(o, 0, sizeof(*o));
			spin_lock_irqsave(&dt_lock, flags);
			fail_locked(j);
			spin_unlock_irqrestore(&dt_lock, flags);
			schedule_work(&dt_fail_work);
			return -1;
		}
		o->priv = j->id;
		return 0;
	} else {
		struct video_bufinfo_t *b = &j->job->out_buf;
		vpd_din_buf_t *o = binfo;

		if (video_preprocess(j->job, NULL) < 0) {
			spin_lock_irqsave(&dt_lock, flags);
			fail_locked(j);
			spin_unlock_irqrestore(&dt_lock, flags);
			schedule_work(&dt_fail_work);
			return -2;
		}
		memset(o, 0, sizeof(*o));
		o->size = b->buf[0].size;
		o->pa = b->buf[0].addr_pa;
		o->va = kaddr(b->buf[0].addr_va, o->pa, o->size, &j->map[0]);
		o->size2 = b->buf[1].size;
		o->pa2 = b->buf[1].addr_pa;
		o->va2 = o->size2 ? kaddr(b->buf[1].addr_va, o->pa2, o->size2, &j->map[1]) : 0;
		o->total = o->size + o->size2;
		o->priv = j->id;
		return 0;
	}
}
EXPORT_SYMBOL(dt_get);

static struct dt_job *taken(unsigned int fd, unsigned int id)
{
	struct dt_job *j;

	list_for_each_entry(j, &dt_jobs, node)
		if (j->fd == fd && j->state == DT_TAKEN && (!id || j->id == id))
			return j;
	return NULL;
}

/* datain: the job's output properties (bitstream size, timestamp) */
static void datain_set_out(struct video_entity_job_t *job, const vpd_din_buf_t *d)
{
	struct video_properties_t *o = &job->out_prop;
	unsigned int n = 0;

	if (!o->p)
		return;
#define OUT(i, v) do { \
	if (n < o->max_p_num) { \
		o->p[n].pch = 0; \
		o->p[n].id = (i); \
		o->p[n].value = (v); \
		n++; \
	} \
} while (0)
	OUT(ID_BITSTREAM_SIZE, d->used_size);
	OUT(ID_TIMESTAMP_H, (unsigned int)(d->timestamp >> 32));
	OUT(ID_TIMESTAMP_L, (unsigned int)d->timestamp);
#undef OUT
	if (n < o->max_p_num)
		o->p[n].id = 0;
}

/*
 * Finishes the taken job of fd that binfo (from dt_get) describes: status
 * >= 0 completes it (datain: with binfo's used_size and timestamp), < 0
 * fails it. 0, or -1 when there is no such job.
 */
int dt_put(unsigned int fd, void *binfo, int status)
{
	struct dt_job *j;
	unsigned long flags;
	unsigned int id = 0;

	if (binfo)
		id = EM_FD_TYPE(fd) == TYPE_DATAOUT ? ((vpd_dout_bs_t *)binfo)->priv :
						    ((vpd_din_buf_t *)binfo)->priv;
	spin_lock_irqsave(&dt_lock, flags);
	j = taken(fd, id);
	if (j)
		list_del(&j->node);
	spin_unlock_irqrestore(&dt_lock, flags);
	if (!j)
		return -1;
	unmap(j);
	if (EM_FD_TYPE(fd) == TYPE_DATAIN && status >= 0 && binfo) {
		datain_set_out(j->job, binfo);
		if (video_postprocess(j->job, NULL) < 0)
			status = -1;
	}
	finish(j->job, status >= 0 ? JOB_STATUS_FINISH : JOB_STATUS_FAIL);
	kfree(j);
	return 0;
}
EXPORT_SYMBOL(dt_put);

void dt_set_fps(unsigned int fd, int fps, int buf_nr)
{
	/* the vendor sizes datain buffer counts from the measured rate; not done */
}
EXPORT_SYMBOL(dt_set_fps);

/* VPD_FREE_DATAOUT_JOB_BY_TIME: fails waiting bitstreams older than ts; their count */
int vpd_dt_free_by_time(unsigned int fd, unsigned long long ts)
{
	struct dt_job *j, *n;
	unsigned long flags;
	int cnt = 0;

	spin_lock_irqsave(&dt_lock, flags);
	list_for_each_entry_safe(j, n, &dt_jobs, node)
		if (j->fd == fd && j->state == DT_WAITING && dout_timestamp(j) < ts) {
			fail_locked(j);
			cnt++;
		}
	spin_unlock_irqrestore(&dt_lock, flags);
	dt_fail_kick();
	return cnt;
}

int vpd_dt_proc_show(struct seq_file *m, void *v)
{
	struct dt_job *j;
	unsigned long flags;
	int i;

	seq_printf(m, "datain: %s, %u jobs\n", registered[0] ? "registered" : "not registered",
		   dt_counts[0]);
	seq_printf(m, "dataout: %s, %u jobs, %u dropped\n",
		   registered[1] ? "registered" : "not registered", dt_counts[1], dt_dropped);
	spin_lock_irqsave(&dt_lock, flags);
	for (i = 0; i < DT_MAX_CHAN; i++)
		if (chans[i].fd)
			seq_printf(m, "  dataout fd %#x jobs %u dropped %u%s\n", chans[i].fd,
				   chans[i].jobs, chans[i].dropped,
				   chans[i].wait_i ? " (waiting for an I frame)" : "");
	list_for_each_entry(j, &dt_jobs, node)
		seq_printf(m, "  fd %#x job %u %s len %u type %d\n", j->fd, j->job->id,
			   j->state == DT_TAKEN ? "taken" : "waiting",
			   EM_FD_TYPE(j->fd) == TYPE_DATAOUT ? j->info.bs_len : datain_size(j->job),
			   j->info.slice_type);
	spin_unlock_irqrestore(&dt_lock, flags);
	vpd_data_proc_show(m);
	return 0;
}
