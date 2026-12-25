// SPDX-License-Identifier: GPL-2.0
/*
 * open_gs scheduler: run buffers (frames of a buffer node, allocated from
 * its ms pools), jobs to the entities through em, their completion, flow
 * ratios, reference-clock ticks, group actions, graph version switches and
 * their notifications, the buffer operations em calls, and the sch_*
 * exports. Builds in the kernel and on the host (tests/gs_test.c).
 *
 * The flow, per running graph version:
 *  - a head entity node (no input buffer node) gets jobs while its output
 *    buffer node has fewer run buffers than its count (gs_set_buffer_count
 *    MAX, else REAL, else 4) and ms gives a buffer; with MODE_FLOW_BY_TICK
 *    and a reference clock, one job per tick;
 *  - a finished job's output buffer becomes READY for every destination
 *    node of its buffer node; each takes it once (by its flow ratio, or the
 *    newest one per tick for flow-by-tick nodes, repeating the last frame
 *    when nothing new came); a buffer is freed when every destination took
 *    it and no job uses it;
 *  - nodes of one group (gs_set_entity_group_action) that take the same
 *    buffer in one pass are put to em as one chain;
 *  - the sources of one buffer node write into the same frame: a source
 *    joins the oldest frame still being produced that it has not written
 *    yet, and the frame is READY when all its producers are done (the
 *    vendor's acquire_run_buffer); the jobs of a group for one such frame
 *    (a display's video windows) go to em as one chain once every member
 *    had its turn, or GS_GROUP_TIMEOUT_MS after the first (the vendor's
 *    group job flow: add_job_to_group, check_to_put_group_job,
 *    fn_group_job_checker);
 *  - keep-frame (not the vendor's; module parameter keep_frame): a
 *    display's frame starts as a copy of the newest one done, and a window
 *    whose picture that frame already shows gets no job on a tick (see
 *    "keep-frame" below).
 */
#include "gs_core.h"

#ifndef HOST_TEST
#include <linux/module.h>
#define GS_EXPORT(sym)	EXPORT_SYMBOL(sym)
#else
#define GS_EXPORT(sym)
#endif

#define BIT64(i)	(1ULL << (i))

/* when gs_service() should run next (ms from now), 0: not needed */
static unsigned int service_ms;
static unsigned int rb_frees;	/* counts rb_free() calls */

static void kick(int all);

static void want_service(unsigned long long ms)
{
	if (!ms)
		ms = 1;
	if (ms > GS_RETRY_MS * 100)
		ms = GS_RETRY_MS * 100;
	if (!service_ms || ms < service_ms)
		service_ms = (unsigned int)ms;
}

/* a version became notify_pending: wake the notification work */
static void notify_soon(struct gs_ver *v)
{
	v->notify_pending = 1;
	gs.notify_wanted = 1;
}

/* ---- actions ---- */

static void job_done_locked(struct gs_job *j);
static void kf_copy_end_locked(struct gs_copy *c, int ok);
static void kf_copy_free_locked(struct gs_copy *c);

void gs_queue_action_locked(int type, ENTITY_FD fd, struct gs_job *job, struct gs_clk *clk)
{
	struct gs_action *a = GS_ZALLOC(sizeof(*a));

	if (!a) {
		gsp_log(0, "gs: out of memory for an action (%d)\n", type);
		if (job) {
			struct gs_job *j, *n;

			for (j = job; j; j = n) {
				n = (struct gs_job *)j->em.next_job;
				j->em.status = JOB_STATUS_FAIL;
				job_done_locked(j);
			}
		}
		return;
	}
	a->type = type;
	a->fd = fd;
	a->job = job;
	a->clk = clk;
	gs_list_add_tail(&a->link, &gs.actions);
}

/* a simulated clock's period (ms) */
static unsigned int clk_period(struct gs_clk *c)
{
	unsigned int p = c->fps > 0 ? 1000 / c->fps : 10;

	return p ? p : 1;
}

static void run_action(struct gs_action *a)
{
	unsigned long flags;
	int r;

	switch (a->type) {
	case ACT_PUTJOB:
		r = em_putjob(&a->job->em);
		if (r < 0) {
			struct gs_job *j, *n;

			if (a->job->en->cnt.pj_fail < 3)
				gsp_log(0, "em_putjob fd %x jid %u refused (%d)\n", a->job->em.fd,
					a->job->em.id, r);
			gsp_lock(&flags);
			gs.putjob_fail++;
			for (j = a->job; j; j = n) {
				n = (struct gs_job *)j->em.next_job;
				j->en->pj_error = 1;
				j->en->cnt.pj_fail++;
				j->em.status = JOB_STATUS_FAIL;
				job_done_locked(j);
			}
			want_service(GS_RETRY_MS);
			gsp_unlock(flags);
		}
		break;
	case ACT_COPY:
		gsp_lock(&flags);
		if (a->copy->abandoned) {	/* given up before it started */
			kf_copy_free_locked(a->copy);
			gsp_unlock(flags);
			break;
		}
		gsp_unlock(flags);
		if (gsp_frame_copy(a->copy) < 0) {
			gsp_lock(&flags);
			if (!a->copy->abandoned)
				kf_copy_end_locked(a->copy, 0);
			kf_copy_free_locked(a->copy);
			gsp_unlock(flags);
		}
		break;
	case ACT_STOP:
		gsp_log(1, "em_stopjob fd %x\n", a->fd);
		em_stopjob((int)a->fd);
		break;
	case ACT_CLOCK:
		r = em_register_clock((int)a->fd, a->clk);
		if (a->clk && r < 0) {
			gsp_lock(&flags);
			if (a->clk->used && a->clk->fd == a->fd) {
				/*
				 * the entity has no clock: tick it ourselves at its fps
				 * (the vendor's sim clock; 100 without an fps, as its)
				 */
				a->clk->sim = 1;
				a->clk->next_ms = gsp_now_ms() + clk_period(a->clk);
				want_service(clk_period(a->clk));
			}
			gsp_unlock(flags);
			gsp_log(1, "clock of fd %x: em_register_clock %d, simulated at %d fps\n", a->fd,
				r, a->clk->fps > 0 ? a->clk->fps : 100);
		} else if (a->clk) {
			a->clk->registered = 1;
		}
		break;
	}
}

void gs_drain(void)
{
	unsigned long flags;

	gsp_lock(&flags);
	if (gs.draining) {
		gsp_unlock(flags);
		return;
	}
	gs.draining = 1;
	while (!gs_list_empty(&gs.actions)) {
		struct gs_action *a = gs_entry(gs.actions.next, struct gs_action, link);

		gs_list_del(&a->link);
		gsp_unlock(flags);
		run_action(a);
		GS_FREE(a);
		gsp_lock(&flags);
	}
	gs.draining = 0;
	gsp_unlock(flags);
}

/* ---- run buffers ---- */

static int bn_limit(struct gs_bnode *b)
{
	if (b->max_cnt > 0)
		return b->max_cnt;
	if (b->real_cnt > 0)
		return b->real_cnt;
	return GS_DEF_BUF_COUNT;
}

static void rb_link(struct gs_rb *rb, struct gs_bnode *b)
{
	rb->magic = GS_RB_MAGIC;
	rb->id = gs.next_rb_id++;
	rb->bn = b;
	rb->ver = b->ver;
	rb->state = RB_OUT_WAIT;
	gs_list_add_tail(&rb->link, &b->rbs);
	b->nrb++;
	if (!rb->dup_of)
		b->nbuf++;
	b->ver->rbs++;
	gs.rbs_live++;
}

static void rb_free(struct gs_rb *rb);

static void rb_maybe_free(struct gs_rb *rb)
{
	if (rb->state == RB_READY && !rb->pending && rb->users <= 0 && !rb->tagged)
		rb_free(rb);
}

static void rb_put(struct gs_rb *rb)
{
	rb->users--;
	rb_maybe_free(rb);
}

static void rb_free(struct gs_rb *rb)
{
	struct gs_rb *parent = rb->dup_of, *src;
	int i;

	for (i = 0; i < EM_MAX_BUF_COUNT; i++)
		if (rb->hdr[i] && ms_buf_free(rb->hdr[i], MS_GS))
			gsp_log(0, "ms_buf_free(%p) of %s failed\n", rb->hdr[i],
				rb->bn ? rb->bn->name : "orphan");
	gs_list_del(&rb->link);
	if (rb->bn) {
		rb->bn->nrb--;
		if (!parent)
			rb->bn->nbuf--;
		rb->ver->rbs--;
	}
	gs.rbs_live--;
	rb_frees++;
	rb->magic = 0;
	src = rb->copy_src;
	GS_FREE(rb->stamp);
	GS_FREE(rb);
	if (src)
		rb_put(src);
	if (parent)
		rb_put(parent);
}

/*
 * What a variable-size buffer really is: ms may hand out less than was
 * asked (the encoder output pool's half-size retry) or two fragments (a
 * ring pool's buffer that wraps from the end of its slot to the start).
 * buf[0] is the first fragment with its own size, buf[1] the second, as
 * the vendor's (em's used[2] split and vpd's copy follow them). Left with
 * the size asked for, an encoder wrote past the buffer and vpd copied
 * past the pool's mapping (an Oops with vpd_lock held).
 */
static void var_fragments(struct video_bufinfo_t *info, void *hdr)
{
	struct video_buf_t *b0 = &info->buf[0], *b1 = &info->buf[1];
	int s0 = ms_get_varbuf_size(hdr, 0), s1 = ms_get_varbuf_size(hdr, 1);

	if (s0 > 0)
		b0->size = s0;
	if (info->count != 1)
		return;		/* buf[1] is a buffer of its own */
	b1->addr_pa = s1 > 0 ? ms_get_buf_pa_idx(hdr, 1) : 0;
	b1->addr_va = s1 > 0 ? ms_get_buf_va_idx(hdr, 1) : 0;
	b1->size = s1 > 0 ? s1 : 0;
	b1->ddr_id = b0->ddr_id;
	b1->mtype = 0;
	b1->buf_header_addr = 0;
}

/*
 * A new output buffer for e. NULL with *nobuf 0: the node has its count
 * of buffers; with *nobuf 1: ms (or memory) had none.
 *
 * A buffer of a variable-size pool is only probed here (need_realloc 0:
 * ms allocates nothing and answers 1 when it could go ahead), as the
 * vendor's allocate_real_buffer does for a new run buffer: the job waits
 * without memory, with need_realloc_val 1 and no address, and gets its
 * buffer from buffer_realloc_func when the entity starts it (em's h26x,
 * jpeg and datain preprocess). ms keeps one incomplete buffer per slot
 * (the producer's fd): a real buffer for every queued job would fill the
 * slot with buffers nobody writes, and the job being started could get
 * none.
 */
/*
 * A frame of e's output buffer node that other sources are producing and e
 * has not written: the oldest one (vendor acquire_run_buffer, type 2).
 */
static struct gs_rb *rb_join(struct gs_enode *e)
{
	struct gs_bnode *b = e->out;
	struct gs_list *l;

	if (b->nsrc < 2 || e->src_idx < 0 || (e->flags & EN_ONSITE))
		return NULL;
	gs_for_each(l, &b->rbs) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		if (rb->state != RB_OUT_WAIT || rb->dup_of || rb->prod_jobs <= 0 ||
		    rb->copying || (rb->prod_mask & BIT64(e->src_idx)))
			continue;
		rb->prod_mask |= BIT64(e->src_idx);
		rb->prod_jobs++;
		return rb;
	}
	return NULL;
}

/*
 * A frame its node's consumers are all done with, held only to be
 * repeated by flow-by-tick nodes (a display's last frame of a window).
 * The vendor's permit to put a producer job counts the frames waiting for
 * the producer, ready, and at consumers (get_permit_count_to_put_job:
 * max - (callback + ready + in-wait + out-wait) - jobs), not the one kept
 * for repeating; its buffer is the pool's "real" count above max (the
 * App's decoder output: max 2, real 3). Counting it held a decoder to one
 * picture per display tick: a burst of bitstreams queued at the decoder
 * until the App's 120 ms puts timed out.
 */
static int rb_parked(const struct gs_rb *rb)
{
	return rb->state == RB_READY && !rb->pending && !rb->tagged && rb->keeps > 0 &&
	       rb->users <= rb->keeps;
}

/*
 * Room for one more frame of b: fewer than its count, not counting frames
 * kept only for repeating, and fewer buffers in all than its real count
 * when that is set above the count (else the count bounds them all, as
 * before). The list is walked only between the two, where a node with a
 * real count above its max can be.
 */
static int bn_room(struct gs_bnode *b)
{
	int limit = bn_limit(b), total = b->real_cnt > limit ? b->real_cnt : limit;
	struct gs_list *l;
	int n = b->nbuf;

	if (n < limit)
		return 1;
	if (n >= total)
		return 0;
	gs_for_each(l, &b->rbs) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		if (!rb->dup_of && rb_parked(rb) && --n < limit)
			return 1;
	}
	return 0;
}

static void kf_start(struct gs_rb *rb, struct gs_bnode *b);

static struct gs_rb *rb_alloc(struct gs_enode *e, int *nobuf)
{
	struct gs_bnode *b = e->out;
	struct gs_rb *rb;
	int i, count;

	*nobuf = 0;
	rb = rb_join(e);
	if (rb)
		return rb;
	/*
	 * the node's count is of buffers: an on-site node's copy (osg on a
	 * display's input) is the same buffer and does not take one more, as
	 * the vendor counts the pool's buffers (ms_get_fixed_buf_nr)
	 */
	if (!bn_room(b))
		return NULL;
	rb = GS_ZALLOC(sizeof(*rb));
	if (!rb) {
		*nobuf = 1;
		return NULL;
	}
	memcpy(&rb->info, &b->info, sizeof(rb->info));
	count = b->info.count;
	if (count < 1)
		count = 1;
	if (count > EM_MAX_BUF_COUNT)
		count = EM_MAX_BUF_COUNT;
	rb->info.count = count;
	for (i = 0; i < count; i++) {
		struct gs_pool *p = b->pool[i] ? b->pool[i] : b->pool[0];
		struct video_buf_t *vb = &rb->info.buf[i];
		user_token_t token = MS_USER_TOKEN(gs.next_rb_id, i);
		void *hdr;

		vb->buf_prop.max_p_num = 0;
		vb->buf_prop.p = NULL;
		if (p->type != POOL_FIXED_SIZE) {
			unsigned int win = vb->vari_win_size ? vb->vari_win_size : vb->size;
			unsigned char realloc = 0;	/* a probe */

			rb->var = 1;
			hdr = ms_varlen_buf_alloc(p->ms_pool, e->fd, win, &realloc, token, 0, MS_GS);
			if (hdr)	/* a probe allocates nothing */
				ms_buf_free(hdr, MS_GS);
			if (!realloc)
				goto nobuf;
			vb->need_realloc_val = 1;
			vb->size = win;
			vb->addr_pa = 0;
			vb->addr_va = 0;
			vb->buf_header_addr = 0;
			if (count == 1) {	/* no second fragment yet */
				rb->info.buf[1].addr_pa = 0;
				rb->info.buf[1].addr_va = 0;
				rb->info.buf[1].size = 0;
			}
			continue;
		}
		hdr = ms_fixed_buf_alloc(p->ms_pool, vb->size, token, b->name, MS_GS, e->fd);
		if (!hdr)
			goto nobuf;
		rb->hdr[i] = hdr;
		vb->addr_pa = ms_get_buf_pa(hdr);
		vb->addr_va = ms_get_buf_va(hdr);
		vb->ddr_id = ms_get_ddr_id(hdr);
		vb->buf_header_addr = (em_va_t)(unsigned long)hdr;
	}
	rb->info.buf[0].buf_prop.max_p_num = GS_PROPS;
	rb->info.buf[0].buf_prop.p = rb->prop;
	rb->producer = e->fd;
	if (e->src_idx >= 0)
		rb->prod_mask = BIT64(e->src_idx);
	rb->prod_jobs = 1;
	kf_start(rb, b);
	rb_link(rb, b);
	return rb;
nobuf:
	while (i--)
		if (rb->hdr[i])
			ms_buf_free(rb->hdr[i], MS_GS);
	GS_FREE(rb);
	gs.alloc_fail++;
	*nobuf = 1;
	return NULL;
}

/* on-site node: its output is its input buffer, carried on in a run buffer of its own */
static struct gs_rb *rb_dup(struct gs_enode *e, struct gs_rb *in)
{
	struct gs_rb *rb = GS_ZALLOC(sizeof(*rb));

	if (!rb)
		return NULL;
	memcpy(&rb->info, &in->info, sizeof(rb->info));
	memcpy(rb->prop, in->prop, sizeof(rb->prop));
	rb->info.buf[0].buf_prop.max_p_num = GS_PROPS;
	rb->info.buf[0].buf_prop.p = rb->prop;
	rb->dup_of = in;
	in->users++;
	rb->var = in->var;
	rb->producer = e->fd;
	rb->producer_onsite = 1;
	rb->prod_jobs = 1;
	rb->frame_time = in->frame_time;
	rb_link(rb, e->out);
	return rb;
}

/* the ms header of buffer i of rb (an on-site copy has its original's) */
static void *rb_hdr(struct gs_rb *rb, int i)
{
	while (rb && rb->dup_of)
		rb = rb->dup_of;
	return rb ? rb->hdr[i] : NULL;
}

/* who takes a buffer produced into b */
static unsigned long long consumers(struct gs_bnode *b, struct gs_rb *rb)
{
	unsigned long long m = 0;
	int i;

	for (i = 0; i < b->ndst; i++) {
		struct gs_enode *d = b->dst[i];
		int onsite = (b->onsite_mask & BIT64(i)) != 0;

		if (d->fd == rb->producer)
			continue;
		/* with an on-site node in b, the others only see what it produced */
		if (b->onsite_mask && !rb->producer_onsite && !onsite)
			continue;
		if (rb->producer_onsite && onsite)
			continue;
		m |= BIT64(i);
	}
	return m;
}

static void consume(struct gs_rb *rb, struct gs_enode *e)
{
	rb->pending &= ~BIT64(e->dst_idx);
	rb_maybe_free(rb);
}

/* a producer of rb is done (its job called back, or it never got one) */
static void rb_producer_done(struct gs_rb *rb)
{
	struct gs_bnode *b = rb->bn;

	if (--rb->prod_jobs > 0)
		return;
	if (rb->prod_ok && b && rb->ver->state == VS_RUNNING) {
		if (!rb->frame_time)
			rb->frame_time = gsp_now_ms();
		rb->state = RB_READY;
		rb->seq = ++b->seq;
		rb->pending = consumers(b, rb);
		rb_maybe_free(rb);
	} else {
		rb_free(rb);
	}
}

/* e will not write rb after all (no job for it) */
static void rb_unclaim(struct gs_rb *rb, struct gs_enode *e)
{
	if (e->src_idx >= 0 && !rb->dup_of)
		rb->prod_mask &= ~BIT64(e->src_idx);
	rb_producer_done(rb);
}

/* ---- jobs ---- */

#define MAX_CHAINS	64
static struct gs_job *chains[MAX_CHAINS];
static int nchains;

static void flush_chains(void)
{
	int i;

	for (i = 0; i < nchains; i++)
		gs_queue_action_locked(ACT_PUTJOB, chains[i]->em.fd, chains[i], NULL);
	nchains = 0;
}

/* ---- groups writing one frame (the vendor's group job flow) ---- */

static int grp_member(struct gs_enode *e)
{
	return (e->flags & EN_GROUP) && e->group_id && e->out && e->out->nsrc > 1 &&
	       !(e->flags & EN_ONSITE);
}

/* e's index among its group (same id, same output buffer node), in node order */
static int grp_index(struct gs_enode *e)
{
	struct gs_list *l;
	int i = 0;

	gs_for_each(l, &e->ver->enodes) {
		struct gs_enode *m = gs_entry(l, struct gs_enode, link);

		if (m == e)
			return i < 64 ? i : 63;
		if (grp_member(m) && m->group_id == e->group_id && m->out == e->out)
			i++;
	}
	return 63;
}

/* the members a group's frame waits for (bmp_total): all that can put jobs */
static unsigned long long grp_expected(struct gs_grp *g)
{
	unsigned long long m = 0;
	struct gs_list *l;
	int i = 0;

	gs_for_each(l, &g->ver->enodes) {
		struct gs_enode *e = gs_entry(l, struct gs_enode, link);

		if (!grp_member(e) || e->group_id != g->id || e->out != g->bn)
			continue;
		if (i < 64 && e->status != ENODE_NO_PJ)
			m |= BIT64(i);
		i++;
	}
	return m;
}

/* j (of a group member) joins the jobs for its output frame */
static int grp_add(struct gs_job *j)
{
	struct gs_enode *e = j->en;
	struct gs_grp *g = NULL;
	struct gs_job **pp;
	struct gs_list *l;

	gs_for_each(l, &gs.groups) {
		struct gs_grp *x = gs_entry(l, struct gs_grp, link);

		if (x->ver == e->ver && x->id == e->group_id && x->out == j->out) {
			g = x;
			break;
		}
	}
	if (!g) {
		g = GS_ZALLOC(sizeof(*g));
		if (!g)
			return -1;
		g->ver = e->ver;
		g->id = e->group_id;
		g->bn = e->out;
		g->out = j->out;
		g->first_ms = gsp_now_ms();
		gs_list_add_tail(&g->link, &gs.groups);
	}
	/* higher group priority first, in arrival order among equals */
	for (pp = &g->root; *pp && (*pp)->en->group_prio >= e->group_prio;
	     pp = (struct gs_job **)&(*pp)->em.next_job)
		;
	j->em.next_job = *pp ? &(*pp)->em : NULL;
	*pp = j;
	g->have |= BIT64(grp_index(e));
	return 0;
}

static void grp_free(struct gs_grp *g)
{
	gs_list_del(&g->link);
	GS_FREE(g);
}

/* a group's jobs for a version that stopped: back as failed, never put */
static void grp_fail(struct gs_grp *g)
{
	struct gs_job *j, *n;

	for (j = g->root; j; j = n) {
		n = (struct gs_job *)j->em.next_job;
		j->em.status = JOB_STATUS_FAIL;
		job_done_locked(j);
	}
	grp_free(g);
}

static void grp_drop_ver(struct gs_ver *v)
{
	struct gs_list *l, *n;

	gs_for_each_safe(l, n, &gs.groups) {
		struct gs_grp *g = gs_entry(l, struct gs_grp, link);

		if (g->ver == v)
			grp_fail(g);
	}
}

/*
 * ---- keep-frame ----
 *
 * A display's input frame is all of its windows (one vpe each, a group,
 * flow-by-tick) drawn into a frame of the display's pool, on every tick of
 * the display's clock: a window without a new picture draws its last one
 * again (the vendor's BUF_REPEAT), since a frame of the pool holds what it
 * was drawn with three or more ticks before. On an NT98332's live view
 * 37-72 % of the scaler's jobs repeated a picture unchanged.
 *
 * Keep-frame instead starts each new frame as a copy of the newest one
 * done (gsp_frame_copy, the HWCOPY engine: the places of the windows kept,
 * kf_rects, or the frame whole), and
 * gives a window a job only when that frame does not show its picture:
 * a new picture, one drawn into no frame since (a job failed, the copy
 * failed), or one last drawn keep_refresh_ms ago (anything else drawn on
 * the frame in place, an OSD the osg node puts on it, a frame written by
 * the CPU, lasts that long at most). Each frame records what it shows of
 * each window (stamp[]: the picture's run buffer and when it was drawn);
 * a copy carries the stamps over, a job sets its window's, a failure
 * clears it. A tick on which no window has anything new puts no frame at
 * all: the display shows the last one on.
 *
 * The copy is made only if some window keeps its picture from it (else
 * every window draws its part, as before), before the frame's chain goes
 * to em: the chain is put when the copy is done, and no window joins the
 * frame meanwhile. A version (a layout change: windows moved, added,
 * removed) starts afresh: its first frame is drawn whole. A buffer node
 * keeps its frames only when every source but on-site ones is a window:
 * a flow-by-tick group member from a fixed-size pool.
 */

#define KF_FAILS_OFF	8	/* copies failed in a row: keep-frame off */
#ifndef GS_COPY_STEP
#define GS_COPY_STEP	4	/* a block's width and place step, bytes (a power of 2) */
#endif

/* keep-frame on, and its engine not given up */
static int kf_on(void)
{
	return !gs.kf_dead && gsp_keep_frame();
}

/* b is a display's input whose frames can be kept */
static int kf_capable(struct gs_bnode *b)
{
	int i, windows = 0;

	if (b->nsrc < 1 || b->nsrc > GS_MAX_PARALLEL)
		return 0;
	for (i = 0; i < EM_MAX_BUF_COUNT; i++)
		if (b->pool[i] && b->pool[i]->type != POOL_FIXED_SIZE)
			return 0;
	for (i = 0; i < b->nsrc; i++) {
		struct gs_enode *e = b->src[i];

		if (e->flags & EN_ONSITE)
			continue;
		if (!(e->flags & EN_FLOW_BY_TICK) || !e->in || !grp_member(e))
			return 0;
		windows++;
	}
	return windows > 0;
}

/* the newest frame of b done (all its windows back), the next one's copy source */
static struct gs_rb *kf_source(struct gs_bnode *b)
{
	struct gs_rb *best = NULL;
	struct gs_list *l;

	gs_for_each(l, &b->rbs) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		if (rb->state == RB_READY && !rb->dup_of && rb->stamp &&
		    (!best || (int)(rb->seq - best->seq) > 0))
			best = rb;
	}
	return best;
}

/* a new frame rb of b: what it shows, and the frame it will be a copy of */
static void kf_start(struct gs_rb *rb, struct gs_bnode *b)
{
	struct gs_rb *src;

	if (!b->kf)
		return;
	rb->stamp = GS_ZALLOC(b->nsrc * sizeof(*rb->stamp));
	if (!rb->stamp)
		return;		/* drawn whole, as without keep-frame */
	rb->nstamp = b->nsrc;
	if (!kf_on())
		return;
	src = kf_source(b);
	if (!src || src->nstamp != rb->nstamp)
		return;
	memcpy(rb->stamp, src->stamp, rb->nstamp * sizeof(*rb->stamp));
	rb->copy_src = src;
	src->users++;
}

/* rb is not a copy of its source after all: it shows only what is drawn into it */
static void kf_release(struct gs_rb *rb, int copied)
{
	struct gs_rb *src = rb->copy_src;
	int i;

	if (!src)
		return;
	rb->copy_src = NULL;
	if (!copied)
		for (i = 0; i < rb->nstamp; i++)
			if (!(rb->prod_mask & BIT64(i)))
				rb->stamp[i].pic = 0;
	rb_put(src);
}

/* frame rb shows window e's picture pic, drawn less than refresh ms ago */
static int kf_shows(struct gs_rb *rb, struct gs_enode *e, struct gs_rb *pic, unsigned int refresh)
{
	struct gs_stamp *st;

	if (!rb || !rb->stamp || e->src_idx >= rb->nstamp)
		return 0;
	st = &rb->stamp[e->src_idx];
	if (!st->pic || st->pic != pic->id + 1)
		return 0;
	return !refresh || gsp_jiffies() - st->ms < refresh;
}

/*
 * e's window overlaps another window of b. The copy goes before the
 * chain, so a kept window drawn above a changed one under it would be
 * painted over by the changed one's job: overlapping windows are drawn
 * every tick in their order, as without keep-frame. A place not known
 * yet (no job back) overlaps nothing.
 */
static int kf_overlaps(struct gs_bnode *b, struct gs_enode *e)
{
	int i;

	if (!e->kf_w || !e->kf_h)
		return 0;
	for (i = 0; i < b->nsrc; i++) {
		struct gs_enode *o = b->src[i];

		if (o == e || (o->flags & EN_ONSITE) || !o->kf_w || !o->kf_h)
			continue;
		if (e->kf_x < o->kf_x + o->kf_w && o->kf_x < e->kf_x + e->kf_w &&
		    e->kf_y < o->kf_y + o->kf_h && o->kf_y < e->kf_y + e->kf_h)
			return 1;
	}
	return 0;
}

/*
 * e's tick without a new picture: no job, since the frame its windows
 * write now (or, with none, the one the next will be a copy of) shows pic
 */
static int kf_skip(struct gs_enode *e, struct gs_rb *pic)
{
	struct gs_bnode *b = e->out;
	struct gs_rb *ref = NULL;
	unsigned int refresh;
	struct gs_list *l;

	if (!b || !b->kf || e->src_idx < 0 || !kf_on() || kf_overlaps(b, e))
		return 0;
	refresh = gsp_keep_refresh_ms();
	/* every frame being written without it, or none: the one the next is a copy of */
	gs_for_each(l, &b->rbs) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		if (rb->state != RB_OUT_WAIT || rb->dup_of || rb->prod_jobs <= 0 ||
		    (rb->prod_mask & BIT64(e->src_idx)))
			continue;
		if (!kf_shows(rb, e, pic, refresh))
			return 0;
		ref = rb;
	}
	return ref || kf_shows(kf_source(b), e, pic, refresh);
}

/* vpd buffer types (kflow_common/usr.h VPD_BUFTYPE_*) of the raster formats */
#define KF_YUV420_SP		0x10
#define KF_YUV420_16X2		0x13
#define KF_YUV422		0x20
#define KF_DST_DIM2		0x105	/* a second output picture of the scaler */

/*
 * A window's job came back done: where it draws and in what frame, from
 * its properties (em's job_in): dst_xy and dst_dim in a dst_bg_dim frame
 * of dst_fmt, chroma right after luma (the scaler addresses it from the
 * frame size). The pool's buffers are often larger (sized for the
 * display's largest mode: 3840x2160 frames on a 1080p screen).
 */
static void kf_props(struct gs_job *j, struct gs_bnode *b)
{
	unsigned int fmt = b->info.buf[0].btype, bw = 0, bh = 0, x = 0, y = 0, w = 0, h = 0;
	struct gs_enode *e = j->en;
	unsigned long long n;
	int i;

	for (i = 0; i < GS_PROPS && j->in_p[i].id; i++) {
		unsigned int v = j->in_p[i].value;

		if (j->in_p[i].pch)
			continue;
		switch (j->in_p[i].id) {
		case ID_DST_BG_DIM:	bw = v >> 16; bh = v & 0xffff; break;
		case ID_DST_FMT:	fmt = v; break;
		case ID_DST_XY:		x = v >> 16; y = v & 0xffff; break;
		case ID_DST_DIM:	w = v >> 16; h = v & 0xffff; break;
		case KF_DST_DIM2:	if (v) b->kf_no_rects = 1; break;
		}
	}
	if (!bw || !bh)
		return;
	if (!w || !h) {		/* the scaler's default: the whole frame */
		w = bw;
		h = bh;
	}
	switch (fmt) {
	case KF_YUV420_SP:
	case KF_YUV420_16X2:
		n = (unsigned long long)bw * bh / 2 * 3;
		break;
	case KF_YUV422:
		n = (unsigned long long)bw * bh * 2;
		break;
	default:
		return;		/* a length not known: the whole buffer */
	}
	if (n > b->info.buf[0].size)
		return;
	/* a version's windows share one frame */
	b->kf_bg_w = bw;
	b->kf_bg_h = bh;
	b->kf_fmt = fmt;
	b->kf_bytes = (unsigned int)n;
	if (x < bw && y < bh) {
		e->kf_x = x;
		e->kf_y = y;
		e->kf_w = w < bw - x ? w : bw - x;
		e->kf_h = h < bh - y ? h : bh - y;
	}
}

/* a window's job into rb came back: what rb shows of it */
static void kf_stamp(struct gs_rb *rb, struct gs_job *j)
{
	struct gs_enode *e = j->en;
	struct gs_stamp *st;

	if (!rb->stamp || e->src_idx < 0 || e->src_idx >= rb->nstamp || (e->flags & EN_ONSITE))
		return;
	st = &rb->stamp[e->src_idx];
	/* the windows' jobs pass failures on (MODE_DO_NOT_CARE_CALLBACK_FAIL): not drawn */
	if (j->em.status != JOB_STATUS_FAIL && j->in) {
		st->pic = j->in->id + 1;
		st->ms = gsp_jiffies();
		if (rb->bn)
			kf_props(j, rb->bn);
	} else {
		st->pic = 0;
	}
}

/* the copy is done (ok) or not: put the chain */
static void kf_copy_end_locked(struct gs_copy *c, int ok)
{
	struct gs_job *j, *n;

	gs_list_del(&c->link);
	c->dst->copying = 0;
	if (ok) {
		gs.kf_copies++;
		gs.kf_rect_copies += c->rects;
		gs.kf_bytes += c->bytes;
		gs.kf_fail_run = 0;
	} else {
		gs.kf_copy_fail++;
		/* an engine that keeps failing: frames drawn whole from now on */
		if (++gs.kf_fail_run >= KF_FAILS_OFF && !gs.kf_dead) {
			gs.kf_dead = 1;
			gsp_log(0, "gs: %d frame copies failed in a row: keep-frame off\n",
				KF_FAILS_OFF);
		}
	}
	kf_release(c->dst, ok);
	if (c->dst->ver && c->dst->ver->state == VS_RUNNING) {
		gs_queue_action_locked(ACT_PUTJOB, c->root->em.fd, c->root, NULL);
		return;
	}
	/* the version stopped meanwhile: back as failed, never put (as grp_fail) */
	for (j = c->root; j; j = n) {
		n = (struct gs_job *)j->em.next_job;
		j->em.status = JOB_STATUS_FAIL;
		job_done_locked(j);
	}
}

/*
 * c is done with: freed, and the frames a copy given up held (the engine
 * may still have been reading src and writing dst) let go
 */
static void kf_copy_free_locked(struct gs_copy *c)
{
	if (c->abandoned) {
		rb_put(c->src);
		rb_put(c->dst);
	}
	GS_FREE(c);
}

/* a block of the frame (x0..x1, y0..y1 in pixels) */
struct kf_box {
	unsigned int x0, y0, x1, y1;
};

/* a merges b when together they are one block: side by side, or one above the other */
static int kf_merge(struct kf_box *a, const struct kf_box *b)
{
	if (a->y0 == b->y0 && a->y1 == b->y1 && b->x0 <= a->x1 && a->x0 <= b->x1) {
		a->x0 = a->x0 < b->x0 ? a->x0 : b->x0;
		a->x1 = a->x1 > b->x1 ? a->x1 : b->x1;
		return 1;
	}
	if (a->x0 == b->x0 && a->x1 == b->x1 && b->y0 <= a->y1 && a->y0 <= b->y1) {
		a->y0 = a->y0 < b->y0 ? a->y0 : b->y0;
		a->y1 = a->y1 > b->y1 ? a->y1 : b->y1;
		return 1;
	}
	return 0;
}

/* frame src into rb whole: each buffer, buffer 0 as far as the windows write it */
static void kf_whole(struct gs_copy *c, struct gs_rb *rb, struct gs_rb *src)
{
	struct gs_bnode *b = rb->bn;
	int i;

	c->n = 0;
	for (i = 0; i < rb->info.count && i < EM_MAX_BUF_COUNT; i++) {
		if (!rb->hdr[i] || !src->hdr[i] || !b->info.buf[i].size)
			continue;
		c->seg[c->n].dst_pa = ms_get_buf_pa(rb->hdr[i]);
		c->seg[c->n].src_pa = ms_get_buf_pa(src->hdr[i]);
		c->seg[c->n].width = i == 0 && b->kf_bytes ? b->kf_bytes : b->info.buf[i].size;
		/* the engine's steps (the frame's buffer is larger, or 4-byte sized) */
		if (((c->seg[c->n].width + 3) & ~3u) <= b->info.buf[i].size)
			c->seg[c->n].width = (c->seg[c->n].width + 3) & ~3u;
		c->seg[c->n].height = 0;
		c->bytes += c->seg[c->n].width;
		c->n++;
	}
}

/*
 * Only the windows that keep their picture from src, as blocks (luma and
 * chroma of a 4:2:0 frame; side by side and stacked windows merged): the
 * copy reads and writes what the windows' jobs would have, not the whole
 * frame. 0 when it cannot (a frame of one buffer in YUV420 only, every
 * window placed, the engine's 4-byte steps), or when the blocks are many
 * or most of the frame anyway: copied whole then.
 */
static int kf_rects(struct gs_copy *c, struct gs_rb *rb, struct gs_rb *src)
{
	struct gs_bnode *b = rb->bn;
	unsigned int bw = b->kf_bg_w, bh = b->kf_bg_h, ydst, ysrc, area = 0;
	struct kf_box box[GS_COPY_SEGS / 2];
	int i, k, n = 0, again;

	if (b->kf_fmt != KF_YUV420_SP || b->kf_no_rects || rb->info.count != 1 || !bw || !bh ||
	    (bw & (GS_COPY_STEP - 1)) || bw > 0x3fff || !rb->hdr[0] || !src->hdr[0])
		return 0;
	for (i = 0; i < rb->nstamp; i++) {
		struct gs_enode *e = b->src[i];
		struct kf_box x;

		if (!rb->stamp[i].pic || (rb->prod_mask & BIT64(i)))
			continue;
		if (!e->kf_w || !e->kf_h)
			return 0;
		/* the engine's steps (GS_COPY_STEP bytes), chroma rows 2 lines: a little more */
		x.x0 = e->kf_x & ~(GS_COPY_STEP - 1);
		x.x1 = (e->kf_x + e->kf_w + GS_COPY_STEP - 1) & ~(GS_COPY_STEP - 1);
		x.y0 = e->kf_y & ~1u;
		x.y1 = (e->kf_y + e->kf_h + 1) & ~1u;
		if (x.x1 > bw)
			x.x1 = bw;
		if (x.y1 > bh)
			x.y1 = bh & ~1u;
		if (x.x1 <= x.x0 || x.y1 <= x.y0)
			continue;
		for (k = 0; k < n && !kf_merge(&box[k], &x); k++)
			;
		if (k < n)
			continue;
		if (n == GS_COPY_SEGS / 2)
			return 0;	/* too many blocks */
		box[n++] = x;
	}
	do {			/* merged boxes may merge again */
		again = 0;
		for (i = 0; i < n; i++)
			for (k = i + 1; k < n; k++)
				if (kf_merge(&box[i], &box[k])) {
					box[k--] = box[--n];
					again = 1;
				}
	} while (again);
	for (i = 0; i < n; i++)
		area += (box[i].x1 - box[i].x0) * (box[i].y1 - box[i].y0);
	if (!n || area >= bw * bh / 10 * 7)
		return 0;
	ydst = ms_get_buf_pa(rb->hdr[0]);
	ysrc = ms_get_buf_pa(src->hdr[0]);
	if ((ydst | ysrc) & 3)
		return 0;
	c->n = 0;
	for (i = 0; i < n; i++) {
		unsigned int off = box[i].y0 * bw + box[i].x0, w = box[i].x1 - box[i].x0;
		unsigned int h = box[i].y1 - box[i].y0, coff = bw * bh + box[i].y0 / 2 * bw + box[i].x0;

		c->seg[c->n].dst_pa = ydst + off;
		c->seg[c->n].src_pa = ysrc + off;
		c->seg[c->n].width = w;
		c->seg[c->n].height = h;
		c->seg[c->n].lineoffset = bw;
		c->n++;
		c->seg[c->n].dst_pa = ydst + coff;
		c->seg[c->n].src_pa = ysrc + coff;
		c->seg[c->n].width = w;
		c->seg[c->n].height = h / 2;
		c->seg[c->n].lineoffset = bw;
		c->n++;
		c->bytes += w * h / 2 * 3;
	}
	c->rects = 1;
	return 1;
}

/*
 * The chain root for frame rb goes to em: first, if a window keeps its
 * picture from rb's source, the copy (1: queued, the chain follows it)
 */
static int kf_put(struct gs_rb *rb, struct gs_job *root)
{
	struct gs_rb *src = rb->copy_src;
	struct gs_action *a;
	struct gs_copy *c;
	int i, need = 0;

	if (!src)
		return 0;
	for (i = 0; i < rb->nstamp; i++)
		if (rb->stamp[i].pic && !(rb->prod_mask & BIT64(i)))
			need = 1;
	if (!need) {
		gs.kf_nocopy++;
		kf_release(rb, 0);
		return 0;
	}
	c = GS_ZALLOC(sizeof(*c));
	a = GS_ZALLOC(sizeof(*a));
	if (!c || !a)
		goto fail;
	if (!kf_rects(c, rb, src))
		kf_whole(c, rb, src);
	if (!c->n)
		goto fail;
	c->root = root;
	c->dst = rb;
	c->src = src;
	c->start_ms = gsp_now_ms();
	gs_list_add_tail(&c->link, &gs.copies);
	rb->copying = 1;
	a->type = ACT_COPY;
	a->copy = c;
	gs_list_add_tail(&a->link, &gs.actions);
	return 1;
fail:
	GS_FREE(c);
	GS_FREE(a);
	gs.kf_copy_fail++;
	kf_release(rb, 0);
	return 0;
}

/* copies the engine did not finish in time: their chains go without them */
static void kf_copy_timeouts(void)
{
	unsigned long long now = gsp_now_ms();
	struct gs_list *l, *n;

	gs_for_each_safe(l, n, &gs.copies) {
		struct gs_copy *c = gs_entry(l, struct gs_copy, link);

		if (now - c->start_ms < GS_COPY_TIMEOUT_MS)
			continue;
		gsp_log(0, "gs: frame copy into %s not done after %d ms: keep-frame off\n",
			c->dst->bn ? c->dst->bn->name : "-", GS_COPY_TIMEOUT_MS);
		/*
		 * freed when the engine reports it (or when it was not started);
		 * until then both frames stay, the engine may still use them
		 */
		c->abandoned = 1;
		c->src->users++;
		c->dst->users++;
		kf_copy_end_locked(c, 0);
		gs.kf_dead = 1;
	}
}

void gs_copy_done(struct gs_copy *c, int ok)
{
	unsigned long flags;

	gsp_lock(&flags);
	if (!c->abandoned)
		kf_copy_end_locked(c, ok);
	kf_copy_free_locked(c);
	gsp_unlock(flags);
	/* the engine's IRQ thread: the scheduling run (em_putjob) from gs's work */
	gsp_kick_soon();
}

/* gsp_kick_soon()'s work */
void gs_kick_dirty(void)
{
	kick(0);
}

/*
 * After a scheduling run: members that had their turn count as there; a
 * frame whose members are all there, or that waited GS_GROUP_TIMEOUT_MS,
 * goes to em as one chain (check_to_put_group_job, fn_group_job_checker).
 */
static void grp_settle(void)
{
	unsigned long long now = gsp_now_ms();
	struct gs_list *l, *n, *gl;

	gs_for_each_safe(l, n, &gs.groups) {
		struct gs_grp *g = gs_entry(l, struct gs_grp, link);
		unsigned long long want;
		struct gs_list *el;
		int i = 0, late;

		if (g->ver->state != VS_RUNNING) {
			grp_fail(g);
			continue;
		}
		gs_for_each(el, &g->ver->enodes) {
			struct gs_enode *e = gs_entry(el, struct gs_enode, link);

			if (!grp_member(e) || e->group_id != g->id || e->out != g->bn)
				continue;
			if (i < 64 && e->grp_turn)
				g->turned |= BIT64(i);
			i++;
		}
		want = grp_expected(g);
		late = now - g->first_ms >= GS_GROUP_TIMEOUT_MS;
		if ((want & ~(g->have | g->turned)) && !late)
			continue;
		if (late) {
			gs.grp_timeout++;
			gsp_log(1, "group %#x: put after %d ms with %#llx of %#llx\n", g->id,
				GS_GROUP_TIMEOUT_MS, g->have, want);
		}
		gs.grp_put++;
		if (!kf_put(g->out, g->root))
			gs_queue_action_locked(ACT_PUTJOB, g->root->em.fd, g->root, NULL);
		grp_free(g);
	}
	/* turns are only taken in the graphs this run scheduled */
	gs_for_each(gl, &gs.graphs) {
		struct gs_graph *gr = gs_entry(gl, struct gs_graph, link);

		if (!gr->curr || !(gr->dirty || gs.sched_all))
			continue;
		gs_for_each(l, &gr->curr->enodes)
			gs_entry(l, struct gs_enode, link)->grp_turn = 0;
	}
}

static void add_chain(struct gs_job *j)
{
	struct gs_enode *e = j->en;
	int i;

	if (j->out && grp_member(e)) {
		if (!grp_add(j))
			return;
		kf_release(j->out, 0);	/* put alone, now: no copy under it */
	}
	if ((e->flags & EN_GROUP) && e->group_id) {
		for (i = 0; i < nchains; i++) {
			struct gs_job *r = chains[i], *t;

			/* a chain goes to its root's entity: one entity type per chain */
			if (r->en->group_id != e->group_id || r->en->ver != e->ver ||
			    r->in != j->in || EM_FD_TYPE(r->en->fd) != EM_FD_TYPE(e->fd))
				continue;
			/* higher group priority first */
			if (e->group_prio > r->en->group_prio) {
				j->em.next_job = &r->em;
				chains[i] = j;
				return;
			}
			for (t = r; t->em.next_job; t = (struct gs_job *)t->em.next_job)
				;
			t->em.next_job = &j->em;
			return;
		}
	}
	if (nchains >= MAX_CHAINS)
		flush_chains();
	chains[nchains++] = j;
}

/* p if it is one of our jobs at an entity (looked up, not dereferenced first) */
static struct gs_job *job_of_locked(void *p)
{
	struct gs_list *l;

	gs_for_each(l, &gs.jobs)
		if ((void *)gs_entry(l, struct gs_job, link) == p)
			return p;
	return NULL;
}

static struct gs_job *job_new(struct gs_enode *e, struct gs_rb *in, struct gs_rb *out)
{
	struct gs_job *j = GS_ZALLOC(sizeof(*j));

	if (!j)
		return NULL;
	j->magic = GS_JOB_MAGIC;
	j->en = e;
	j->in = in;
	j->out = out;
	j->em.id = gs.next_job_id++;
	if (!gs.next_job_id)
		gs.next_job_id = 1;
	j->em.ver = (unsigned int)e->ver->ver_no;
	j->em.fd = (int)e->fd;
	j->em.priority = (e->flags & EN_HIGH_PRIO) ? PRIORITY_HIGH : PRIORITY_NORMAL;
	j->em.group_id = (int)e->group_id;
	j->em.src_callback = gs_job_callback;
	j->em.in_prop.max_p_num = GS_PROPS;
	j->em.in_prop.p = j->in_p;
	j->em.out_prop.max_p_num = GS_PROPS;
	j->em.out_prop.p = j->out_p;
	if (in) {
		memcpy(&j->em.in_buf, &in->info, sizeof(j->em.in_buf));
		in->users++;
		j->em.root_time = in->frame_time;
	} else {
		j->em.root_time = gsp_now_ms();
	}
	if (out)
		memcpy(&j->em.out_buf, &out->info, sizeof(j->em.out_buf));
	j->jiffies = gsp_jiffies();
	if (!e->jobs)
		e->oldest_jiffies = j->jiffies;
	e->jobs++;
	e->ver->jobs++;
	e->cnt.putjob++;
	gs_list_add_tail(&j->link, &gs.jobs);
	gs.jobs_live++;
	gsp_module_hold(1);	/* em calls gs_job_callback() for it: no unload until then */
	return j;
}

static void job_done_locked(struct gs_job *j)
{
	struct gs_enode *e = j->en;
	struct gs_ver *v = e->ver;
	int ok = j->em.status != JOB_STATUS_FAIL || (e->flags & EN_NOT_CARE_CB_FAIL);

	if (ok)
		e->cnt.cb_succ++;
	else
		e->cnt.cb_fail++;
	e->jobs--;
	v->jobs--;
	if (e->jobs)
		e->oldest_jiffies = gsp_jiffies();
	if (j->out) {
		struct gs_rb *rb = j->out;

		if (ok && v->state == VS_RUNNING) {
			em_va_t hdrs[EM_MAX_BUF_COUNT];
			int i;

			/* what the entity wrote back (sizes, dimensions); addresses are ours */
			for (i = 0; i < EM_MAX_BUF_COUNT; i++)
				hdrs[i] = rb->info.buf[i].buf_header_addr;
			memcpy(&rb->info, &j->em.out_buf, sizeof(rb->info));
			for (i = 0; i < EM_MAX_BUF_COUNT; i++) {
				rb->info.buf[i].buf_header_addr = hdrs[i];
				if (i) {
					rb->info.buf[i].buf_prop.max_p_num = 0;
					rb->info.buf[i].buf_prop.p = NULL;
				}
			}
			rb->info.buf[0].buf_prop.max_p_num = GS_PROPS;
			rb->info.buf[0].buf_prop.p = rb->prop;
			if (!rb->frame_time)
				rb->frame_time = j->em.root_time ? j->em.root_time : gsp_now_ms();
			rb->prod_ok = 1;
		}
		kf_stamp(rb, j);
		rb_producer_done(rb);
	}
	if (j->in) {
		struct gs_rb *in = j->in;

		if ((e->flags & EN_FLOW_BY_TICK) && ok && v->state == VS_RUNNING && e->keep != in &&
		    !j->repeat) {
			/* the frame shown last: repeated on ticks without a new one */
			if (e->keep) {
				e->keep->keeps--;
				rb_put(e->keep);
			}
			e->keep = in;
			in->users++;
			in->keeps++;
		}
		rb_put(in);
	}
	gs_list_del(&j->link);
	gs.jobs_live--;
	gsp_module_hold(0);
	j->magic = 0;
	GS_FREE(j);
	if (v->state != VS_RUNNING)
		gs_ver_check_finished_locked(v);
}

int gs_job_callback(void *p)
{
	struct video_entity_job_t *root = p;
	struct video_entity_job_t *n;
	unsigned long flags;

	if (!root)
		return -1;
	gsp_module_hold(1);	/* the jobs' references go below: keep the module to the end */
	gsp_lock(&flags);
	for (; root; root = n) {
		struct gs_job *j = job_of_locked(root);

		if (!j) {
			gsp_log(0, "gs: callback of an unknown job %p\n", root);
			break;
		}
		n = root->next_job;
		j->en->ver->graph->dirty = 1;
		job_done_locked(j);
	}
	gsp_unlock(flags);
	kick(0);		/* also wakes the notifications when a version finished */
	gsp_module_hold(0);
	return 0;
}

/* ---- scheduling ---- */

/* METHOD_BY_RATIO: of every ratio_in input frames, take ratio_out */
static int ratio_take(struct gs_enode *e)
{
	if (e->ratio_out >= e->ratio_in || e->ratio_in <= 0)
		return 1;
	e->ratio_acc += e->ratio_out;
	if (e->ratio_acc >= e->ratio_in) {
		e->ratio_acc -= e->ratio_in;
		return 1;
	}
	return 0;
}

/* e takes rb (READY, pending for e): 0 done, -1 blocked on its output */
static int take(struct gs_enode *e, struct gs_rb *rb)
{
	struct gs_rb *out = NULL;
	struct gs_job *j;
	int nobuf = 0;

	if (e->status == ENODE_DIRECT_CB || e->status == ENODE_DIRECT_CB_WITH_BUF) {
		e->cnt.dircb++;
		consume(rb, e);
		return 0;
	}
	if (e->out) {
		out = (e->flags & EN_ONSITE) ? rb_dup(e, rb) : rb_alloc(e, &nobuf);
		if (!out) {
			if (e->flags & EN_NON_BLOCKING) {
				e->cnt.skip++;
				consume(rb, e);
				return 0;
			}
			/*
			 * a full buffer node gets a frame back through a job
			 * callback or a pass, which both schedule again: only
			 * ms running dry needs the retry (and a tick node's
			 * tick stays due meanwhile)
			 */
			if (nobuf || !(e->flags & EN_FLOW_BY_TICK))
				e->blocked = 1;
			if (nobuf)
				e->cnt.nobuf++;
			return -1;
		}
		out->frame_time = rb->frame_time;
	}
	j = job_new(e, rb, out);
	if (!j) {
		if (out)
			rb_unclaim(out, e);
		e->blocked = 1;
		return -1;
	}
	consume(rb, e);
	add_chain(j);
	return 0;
}

static void sched_head(struct gs_enode *e, int ticked)
{
	int n = 0, nobuf;

	if (!e->out || (e->flags & EN_ONSITE))
		return;
	for (;;) {
		struct gs_rb *rb;
		struct gs_job *j;

		if (ticked && n >= 1)
			break;
		rb = rb_alloc(e, &nobuf);
		if (!rb) {
			if (nobuf) {
				e->blocked = 1;
				e->cnt.nobuf++;
			}
			break;
		}
		rb->frame_time = gsp_now_ms();
		if (e->status == ENODE_DIRECT_CB || e->status == ENODE_DIRECT_CB_WITH_BUF) {
			e->cnt.dircb++;
			rb_unclaim(rb, e);
			break;
		}
		j = job_new(e, NULL, rb);
		if (!j) {
			rb_unclaim(rb, e);
			e->blocked = 1;
			break;
		}
		add_chain(j);
		n++;
	}
}

/*
 * A flow-by-tick node's tick: its newest input frame, older ones dropped,
 * or its last frame again (the vendor's BUF_REPEAT), so that every window
 * of a display is drawn into every display frame. 1: done (a job, nothing
 * to show yet, or the tick dropped); 0: not now, the tick stays due.
 * - No frame yet (a window whose camera has not sent one, or never will):
 *   nothing, and the other windows are drawn without it from the first
 *   tick on, as the vendor's (a direct callback on every tick; MODE_NEED_INBUF
 *   does not hold the others back, see README).
 * - Its previous job still out: the tick is dropped, as the vendor's
 *   time-sync skips a source whose run buffer before is not done
 *   (check_run_buffer). A display's windows go to em as one chain, so all
 *   of them skip that tick alike; on a busy CPU (the 32-bit NBD App's one
 *   core) the display then gives way to the decoders, as the vendor's.
 * - No output frame free (the display holds them all; its callback for
 *   the frame it let go at this frame end comes after the clock report):
 *   the tick stays due and the frame coming back schedules again, so it
 *   is served late rather than lost (the vendor ticks right after its
 *   callbacks have freed the frame).
 */
static int sched_tick(struct gs_enode *e)
{
	unsigned long long bit = BIT64(e->dst_idx);
	struct gs_rb *newest = NULL, *out = NULL;
	struct gs_list *l, *nx;
	struct gs_job *j;
	int nobuf = 1;		/* rb_dup (on-site) failing: an allocation, retried by the service */

	if (e->jobs) {
		e->cnt.tick_drop++;
		return 1;
	}
	gs_for_each_safe(l, nx, &e->in->rbs) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		if (rb->state != RB_READY || !(rb->pending & bit))
			continue;
		if (newest) {
			/* an older frame nobody showed: dropped for this node */
			e->cnt.skip++;
			consume(newest, e);
		}
		newest = rb;
	}
	if (newest)
		return take(e, newest) == 0 ? 1 : (e->cnt.tick_wait++, 0);
	if (!e->keep)
		return 1;
	if (kf_skip(e, e->keep)) {
		e->cnt.kept++;
		return 1;
	}
	if (e->out) {
		out = (e->flags & EN_ONSITE) ? rb_dup(e, e->keep) : rb_alloc(e, &nobuf);
		if (!out) {
			if (nobuf)
				e->blocked = 1;
			goto wait;
		}
	}
	j = job_new(e, e->keep, out);
	if (!j) {
		if (out)
			rb_unclaim(out, e);
		e->blocked = 1;
		goto wait;
	}
	j->repeat = 1;
	e->cnt.repeat++;
	add_chain(j);
	return 1;
wait:
	e->cnt.tick_wait++;
	return 0;
}

static void sched_consumer(struct gs_enode *e)
{
	struct gs_bnode *b = e->in;
	unsigned long long bit;
	struct gs_list *l, *nx;

	if (e->dst_idx < 0)
		return;
	bit = BIT64(e->dst_idx);
	gs_for_each_safe(l, nx, &b->rbs) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		if (rb->state != RB_READY || !(rb->pending & bit))
			continue;
		if (!ratio_take(e)) {
			e->cnt.skip++;
			consume(rb, e);
			continue;
		}
		if (take(e, rb) < 0)
			break;
	}
}

static void sched_enode(struct gs_enode *e)
{
	int tick = (e->flags & EN_FLOW_BY_TICK) && e->clk;

	e->blocked = 0;
	/*
	 * a group member's turn: any pass without a clock (or when it cannot
	 * put); with one, its tick once done (below), not while it waits
	 */
	if (!tick || e->pj_error)
		e->grp_turn = 1;
	if (e->status == ENODE_NO_PJ || e->pj_error)
		return;
	if (!tick) {
		if (!e->in)
			sched_head(e, 0);
		else
			sched_consumer(e);
		return;
	}
	if (!e->tick_due)
		return;
	if (!e->in) {
		if (!((e->flags & EN_TICK_ONE_JOB) && e->jobs))
			sched_head(e, 1);	/* MODE_TICK_ONE_JOB: none while one is out */
	} else if (e->dst_idx >= 0 && !sched_tick(e)) {
		return;		/* still due */
	}
	e->tick_due = 0;
	e->grp_turn = 1;
	e->cnt.tick++;
}

static int clk_active(struct gs_clk *c)
{
	return c->used && c->magic == GS_CLK_MAGIC;
}

/*
 * When the service has to run next: the group timeout, the next tick of a
 * simulated clock, a version stopping, a node waiting for a buffer or
 * after a refused job. Only as often as that: a clock alone does not
 * wake it every GS_RETRY_MS.
 */
static void update_need_service(void)
{
	unsigned long long now = gsp_now_ms();
	struct gs_list *gl, *l;
	int i;

	gs_for_each(l, &gs.groups) {
		struct gs_grp *g = gs_entry(l, struct gs_grp, link);
		unsigned long long due = g->first_ms + GS_GROUP_TIMEOUT_MS;

		want_service(due > now ? due - now : 1);
	}
	gs_for_each(l, &gs.copies) {
		struct gs_copy *c = gs_entry(l, struct gs_copy, link);
		unsigned long long due = c->start_ms + GS_COPY_TIMEOUT_MS;

		want_service(due > now ? due - now : 1);
	}
	for (i = 0; i < GS_MAX_CLOCKS; i++) {
		struct gs_clk *c = &gs.clk[i];

		if (clk_active(c) && c->sim)
			want_service(c->next_ms > now ? c->next_ms - now : 1);
	}
	gs_for_each(gl, &gs.vers) {
		struct gs_ver *v = gs_entry(gl, struct gs_ver, all);

		if (v->state == VS_STOPPING)
			want_service(GS_RETRY_MS);
		/*
		 * a node that waits (a buffer from ms, a refused job) is in a
		 * graph this run scheduled; others asked for the service before
		 */
		if (v->state != VS_RUNNING || !(v->graph->dirty || gs.sched_all))
			continue;
		gs_for_each(l, &v->enodes) {
			struct gs_enode *e = gs_entry(l, struct gs_enode, link);

			if (e->blocked || e->pj_error) {
				want_service(GS_RETRY_MS);
				break;
			}
		}
	}
}

static void sched_pass(void)
{
	struct gs_list *gl, *l;

	gs_for_each(gl, &gs.graphs) {
		struct gs_graph *g = gs_entry(gl, struct gs_graph, link);
		struct gs_ver *v = g->curr;

		if (!v || v->state != VS_RUNNING || !(g->dirty || gs.sched_all))
			continue;
		g->runs++;
		/* high priority nodes first */
		gs_for_each(l, &v->enodes) {
			struct gs_enode *e = gs_entry(l, struct gs_enode, link);

			if (e->flags & EN_HIGH_PRIO)
				sched_enode(e);
		}
		gs_for_each(l, &v->enodes) {
			struct gs_enode *e = gs_entry(l, struct gs_enode, link);

			if (!(e->flags & EN_HIGH_PRIO))
				sched_enode(e);
		}
		flush_chains();
	}
	flush_chains();
}

/*
 * A scheduling run over the graphs marked dirty (a job of theirs came
 * back, their clock ticked), or all of them (gs.sched_all: an apply, the
 * service). A graph's frames, jobs and ticks only change through its own
 * callbacks and clock, or the service (retries for ms buffers, timeouts):
 * the 64-bit NBD App's audio jobs (~170/s) need not walk its video graph.
 */
void gs_sched_locked(void)
{
	unsigned int before;
	struct gs_list *gl;
	int pass = 0;

	/* a buffer freed late in a pass (a node skipped a frame) can feed a head earlier in it */
	do {
		before = rb_frees;
		sched_pass();
	} while (rb_frees != before && ++pass < 4);
	grp_settle();
	update_need_service();
	gs.sched_all = 0;
	gs_for_each(gl, &gs.graphs)
		gs_entry(gl, struct gs_graph, link)->dirty = 0;
}

/*
 * Schedule and run what it decided. One CPU at a time: a kick while
 * another runs (a callback on another CPU, or from inside em_putjob) only
 * asks it to go round once more, instead of spinning on the lock for a
 * scheduling run of its own.
 */
static void kick(int all)
{
	unsigned long flags;
	unsigned int svc;
	int wake;

	gsp_lock(&flags);
	if (all)
		gs.sched_all = 1;
	if (gs.kicking) {
		gs.kick_again = 1;
		gsp_unlock(flags);
		return;
	}
	gs.kicking = 1;
	do {
		gs.kick_again = 0;
		gs_sched_locked();
		gsp_unlock(flags);
		gs_drain();
		gsp_lock(&flags);
	} while (gs.kick_again);
	gs.kicking = 0;
	svc = service_ms;
	service_ms = 0;
	wake = gs.notify_wanted;
	gs.notify_wanted = 0;
	gsp_unlock(flags);
	if (svc)
		gsp_service_later(svc);
	if (wake)
		gsp_wake_notify();
}

/* a scheduling run over every graph (an apply, the service) */
void gs_kick(void)
{
	kick(1);
}

/* ---- reference clocks ---- */

struct gs_clk *gs_clk_get_locked(ENTITY_FD fd, struct gs_ver *v, int fps)
{
	int i;

	for (i = 0; i < GS_MAX_CLOCKS; i++) {
		struct gs_clk *c = &gs.clk[i];

		if (c->used)
			continue;
		memset(c, 0, sizeof(*c));
		c->magic = GS_CLK_MAGIC;
		c->used = 1;
		c->fd = fd;
		c->ver = v;
		c->fps = fps;
		return c;
	}
	gsp_log(0, "gs: no room for the clock of fd %x (%d clocks)\n", fd, GS_MAX_CLOCKS);
	return NULL;
}

void gs_clk_put_locked(struct gs_clk *c)
{
	c->used = 0;
	c->sim = 0;
	c->ver = NULL;
}

static void tick_locked(struct gs_clk *c)
{
	struct gs_list *l;

	c->time_ms = gsp_now_ms();
	c->ticks++;
	if (!c->ver || c->ver->state != VS_RUNNING)
		return;
	c->ver->graph->dirty = 1;
	gs_for_each(l, &c->ver->enodes) {
		struct gs_enode *e = gs_entry(l, struct gs_enode, link);

		if ((e->flags & EN_FLOW_BY_TICK) && e->clk == c)
			e->tick_due = 1;
	}
}

/*
 * An entity's report of its time (ms, e.g. at every display frame): a gs
 * tick once 1000 / fps ms of it have passed, as the vendor's
 * fn_entity_clock_tick (a display at 60 Hz drives a 25 fps clock). The
 * first report only sets the start. Without an fps every report ticks.
 * A report ticks once; a second period passed by the same report (a
 * display rate equal to the fps, whole-ms reports: 33 + 33 + 34 ms at 30)
 * is owed to the next report, one at most. A long pause gives one tick
 * and starts over.
 */
static int ent_report_locked(struct gs_clk *c, unsigned int now)
{
	unsigned int diff;
	int pause;

	c->ent_calls++;
	if (c->fps <= 0)
		return 1;
	if (!c->ent_seen) {
		c->ent_seen = 1;
		c->ent_last = now;
		return 0;
	}
	diff = now - c->ent_last;
	c->ent_last = now;
	pause = diff > 1000;
	if (pause)
		diff = 1000;		/* a long pause: one tick, not a burst */
	c->ent_acc += diff * (unsigned int)c->fps;
	if (c->ent_acc < 1000)
		return 0;
	c->ent_acc -= 1000;
	if (pause)
		c->ent_acc = 0;		/* after a pause: start over */
	else if (c->ent_acc >= 2000)
		c->ent_acc = 1000 + c->ent_acc % 1000;	/* one tick owed at most */
	return 1;
}

/* em's entity_clock_tick: an entity (display) reports its frame clock */
int gs_clock_tick(void *clk, unsigned int last_jiffies, void *last_job)
{
	struct gs_clk *c = clk;
	unsigned long flags;
	int i, ok = 0;

	(void)last_job;
	gsp_lock(&flags);
	for (i = 0; i < GS_MAX_CLOCKS; i++)
		if (c == &gs.clk[i] && clk_active(c))
			ok = 1;
	if (ok)
		ok = ent_report_locked(c, last_jiffies);
	if (ok)
		tick_locked(c);
	gsp_unlock(flags);
	if (ok)
		kick(0);
	return 0;
}

/* ---- graph version switch ---- */

static int in_ver(struct gs_ver *v, ENTITY_FD fd)
{
	return v && gs_find_enode(v, fd) != NULL;
}

#define GS_CLK_DEPTH	8	/* nodes searched downstream for a reference clock */

/* the reference clock of the first node with one downstream of e (e included) */
static struct gs_clk *clk_downstream(struct gs_enode *e, int depth)
{
	int i;

	if ((e->flags & EN_REF_CLOCK) && e->clk)
		return e->clk;
	if (!depth || !e->out)
		return NULL;
	for (i = 0; i < e->out->ndst; i++) {
		struct gs_clk *c = clk_downstream(e->out->dst[i], depth - 1);

		if (c)
			return c;
	}
	return NULL;
}

void gs_ver_switch_locked(struct gs_ver *old, struct gs_ver *nv)
{
	struct gs_graph *g = nv->graph;
	struct gs_clk *first = NULL;
	struct gs_list *l, *bl;
	int i;

	g->prev = old;
	g->curr = nv;
	nv->state = VS_RUNNING;
	gs_for_each(bl, &nv->bnodes) {
		struct gs_bnode *b = gs_entry(bl, struct gs_bnode, link);

		b->onsite_mask = 0;
		for (i = 0; i < b->ndst; i++)
			if (b->dst[i]->flags & EN_ONSITE)
				b->onsite_mask |= BIT64(i);
		b->kf = kf_capable(b);
	}
	gs_for_each(l, &nv->enodes) {
		struct gs_enode *e = gs_entry(l, struct gs_enode, link);

		e->ratio_acc = 0;
		e->pj_error = 0;
		e->clk = NULL;
		if (e->flags & EN_REF_CLOCK) {
			struct gs_clk *c = gs_clk_get_locked(e->fd, nv, e->clk_fps);

			if (c) {
				e->clk = c;
				if (!first)
					first = c;
				gs_queue_action_locked(ACT_CLOCK, e->fd, NULL, c);
			}
		}
	}
	/*
	 * flow-by-tick nodes without a clock of their own follow the clock of
	 * the display (reference clock) they feed, else the version's first
	 */
	gs_for_each(l, &nv->enodes) {
		struct gs_enode *e = gs_entry(l, struct gs_enode, link);

		if ((e->flags & EN_FLOW_BY_TICK) && !e->clk) {
			e->clk = clk_downstream(e, GS_CLK_DEPTH);
			if (!e->clk)
				e->clk = first;
		}
	}
	if (!old)
		return;
	old->state = VS_STOPPING;
	old->stop_jiffies = gsp_jiffies();
	for (i = 0; i < GS_MAX_CLOCKS; i++) {
		struct gs_clk *c = &gs.clk[i];

		if (!clk_active(c) || c->ver != old)
			continue;
		if (!in_ver(nv, c->fd) || !(gs_find_enode(nv, c->fd)->flags & EN_REF_CLOCK))
			gs_queue_action_locked(ACT_CLOCK, c->fd, NULL, NULL);
		gs_clk_put_locked(c);
	}
	gs_for_each(l, &old->enodes) {
		struct gs_enode *e = gs_entry(l, struct gs_enode, link);

		e->clk = NULL;
		if (e->keep) {
			struct gs_rb *k = e->keep;

			e->keep = NULL;
			k->keeps--;
			rb_put(k);
		}
		if ((!in_ver(nv, e->fd) || (e->flags & EN_STOP_WHEN_APPLY)) && !gs_no_stop(e->fd))
			gs_queue_action_locked(ACT_STOP, e->fd, NULL, NULL);
	}
	grp_drop_ver(old);
	gs_ver_check_finished_locked(old);
}

/* a replaced version is done once its jobs are back: free its frames, notify */
void gs_ver_check_finished_locked(struct gs_ver *v)
{
	struct gs_list *bl, *l, *n;
	int again = 1;

	if (v->state != VS_STOPPING)
		return;
	/* frames nobody took are dropped: the new version starts afresh */
	while (again) {
		again = 0;
		gs_for_each(bl, &v->bnodes) {
			struct gs_bnode *b = gs_entry(bl, struct gs_bnode, link);

			gs_for_each_safe(l, n, &b->rbs) {
				struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

				if (rb->state == RB_READY && rb->pending) {
					rb->pending = 0;
					if (!rb->users && !rb->tagged) {
						rb_free(rb);
						again = 1;
						break;
					}
				}
			}
			if (again)
				break;
		}
	}
	if (v->jobs)
		return;
	/* tagged frames outlive the version (sch_set_reserve_tag) */
	gs_for_each(bl, &v->bnodes) {
		struct gs_bnode *b = gs_entry(bl, struct gs_bnode, link);

		gs_for_each_safe(l, n, &b->rbs) {
			struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

			if (!rb->tagged)
				continue;
			gs_list_del(&rb->link);
			b->nrb--;
			if (!rb->dup_of)
				b->nbuf--;
			v->rbs--;
			rb->bn = NULL;
			rb->ver = NULL;
			rb->users = 0;
			rb->keeps = 0;
			rb->pending = 0;
			if (rb->dup_of) {
				rb_put(rb->dup_of);
				rb->dup_of = NULL;
			}
			gs_list_add_tail(&rb->link, &gs.orphans);
		}
	}
	if (v->rbs)
		return;
	v->state = VS_FINISHED;
	notify_soon(v);
	gsp_log(1, "graph %s ver %d finished\n", v->name, v->ver_no);
}

/* ---- notifications ---- */

void gs_deliver_notifications(void)
{
	for (;;) {
		struct gs_pool *pools[64];
		fn_graph_notify_t fn = NULL;
		void *priv = NULL;
		struct gs_list *l, *bl;
		unsigned long flags;
		int id = 0, ver_no = 0, np = 0, i, k;
		struct gs_ver *v = NULL;

		gsp_lock(&flags);
		gs_for_each(l, &gs.vers) {
			struct gs_ver *x = gs_entry(l, struct gs_ver, all);

			if (x->notify_pending == 1) {
				v = x;
				break;
			}
		}
		if (!v) {
			gsp_unlock(flags);
			return;
		}
		v->notify_pending = 0;
		fn = v->graph->notify;
		priv = v->graph->priv;
		id = v->id;
		ver_no = v->ver_no;
		gs_for_each(bl, &v->bnodes) {
			struct gs_bnode *b = gs_entry(bl, struct gs_bnode, link);

			for (i = 0; i < EM_MAX_BUF_COUNT; i++) {
				struct gs_pool *p = b->pool[i];

				if (!p || p->last_notify_ver == ver_no)
					continue;
				for (k = 0; k < np; k++)
					if (pools[k] == p)
						break;
				if (k == np && np < 64) {
					p->last_notify_ver = ver_no;
					pools[np++] = p;
				}
			}
		}
		gs.notified++;
		gsp_unlock(flags);
		for (k = 0; k < np; k++)
			ms_notify_fromGs(pools[k]->ms_pool, ver_no);
		gsp_log(1, "notify graph ver %d (id %d) idle\n", ver_no, id);
		if (fn) {
			/* as the vendor: the empty version 0 is reported as (0, 0, NULL) */
			if (ver_no == 0)
				fn(GRAPH_VER_IDLE, 0, NULL);
			else
				fn(GRAPH_VER_IDLE, id, priv);
		}
	}
}

/* ---- periodic service: retries, simulated clocks, apply timeouts ---- */

void gs_service(void)
{
	unsigned long long now = gsp_now_ms();
	unsigned long flags;
	struct gs_list *gl, *l;
	int i, notify = 0;

	gsp_lock(&flags);
	for (i = 0; i < GS_MAX_CLOCKS; i++) {
		struct gs_clk *c = &gs.clk[i];
		unsigned long long period;

		if (!clk_active(c) || !c->sim)
			continue;
		period = clk_period(c);
		if (now >= c->next_ms) {
			tick_locked(c);
			c->next_ms += period;
			if (c->next_ms <= now)
				c->next_ms = now + period;
		}
	}
	gs_for_each(gl, &gs.vers) {
		struct gs_ver *v = gs_entry(gl, struct gs_ver, all);

		if (v->state == VS_RUNNING) {
			gs_for_each(l, &v->enodes)
				gs_entry(l, struct gs_enode, link)->pj_error = 0;
		} else if (v->state == VS_STOPPING &&
			   (int)(gsp_jiffies() - v->stop_jiffies) >= gs.apply_timeout_ms) {
			/* jobs that never came back: give up waiting, as the vendor's timeout */
			gsp_log(0, "graph %s ver %d: %d job(s), %d buffer(s) still out after %d ms\n",
				v->name, v->ver_no, v->jobs, v->rbs, gs.apply_timeout_ms);
			v->state = VS_FINISHED;
			notify_soon(v);
			gs.forced++;
			notify = 1;
		}
	}
	kf_copy_timeouts();
	gsp_unlock(flags);
	gs_kick();
	if (notify)
		gsp_wake_notify();
}

/* ---- buffer operations for em ---- */


static struct gs_resv *resv_find(unsigned int pa, unsigned int ddr, unsigned int tag)
{
	struct gs_list *l;

	gs_for_each(l, &gs.resvs) {
		struct gs_resv *r = gs_entry(l, struct gs_resv, link);

		if (r->pa == pa && r->ddr == ddr && r->tag == tag)
			return r;
	}
	return NULL;
}

/*
 * buffer_reserve_func: an entity keeps job's buffers (dir 0 input, 1
 * output; index 0 all, n buffer n-1) past the job, under its owner tag.
 */
int gs_buf_reserve(void *job, int index, int dir, unsigned int bitmap)
{
	struct video_bufinfo_t *bi;
	struct gs_job *j;
	struct gs_rb *rb;
	unsigned long flags;
	int i, ret = 0;

	gsp_lock(&flags);
	j = job_of_locked(job);
	if (!j) {
		gsp_unlock(flags);
		gsp_log(0, "buffer_reserve_func: not a gs job %p\n", job);
		return -1;
	}
	bi = dir ? &j->em.out_buf : &j->em.in_buf;
	rb = dir ? j->out : j->in;
	for (i = 0; i < bi->count && i < EM_MAX_BUF_COUNT; i++) {
		struct video_buf_t *vb = &bi->buf[i];
		struct gs_resv *r;

		if ((index && index != i + 1) || !vb->addr_pa)
			continue;
		ret = ms_reserve_buffer((void *)(unsigned long)vb->addr_pa, (enum MS_TAG)bitmap,
					vb->ddr_id, (unsigned int)j->em.fd);
		if (ret < 0) {
			gsp_log(0, "ms_reserve_buffer pa %x fd %x: %d\n", vb->addr_pa, j->em.fd, ret);
			break;
		}
		r = resv_find(vb->addr_pa, vb->ddr_id, bitmap);
		if (!r) {
			r = GS_ZALLOC(sizeof(*r));
			if (!r) {
				ret = -1;
				break;
			}
			r->pa = vb->addr_pa;
			r->ddr = vb->ddr_id;
			r->tag = bitmap;
			r->hdr = rb ? rb_hdr(rb, i) : (void *)(unsigned long)vb->buf_header_addr;
			gs_list_add_tail(&r->link, &gs.resvs);
		}
		r->count++;
	}
	gsp_unlock(flags);
	return ret < 0 ? ret : 0;
}

/* buffer_free_func: the reservation ends (binfo carries pa and ddr of each buffer) */
int gs_buf_free(void *binfo, int index, unsigned int bitmap)
{
	struct video_bufinfo_t *bi = binfo;
	unsigned long flags;
	int i, ret = 0;

	if (!bi)
		return -1;
	for (i = 0; i < bi->count && i < EM_MAX_BUF_COUNT; i++) {
		struct video_buf_t *vb = &bi->buf[i];
		struct gs_resv *r;
		void *hdr = NULL;
		int rr;

		if ((index && index != i + 1) || !vb->addr_pa)
			continue;
		gsp_lock(&flags);
		r = resv_find(vb->addr_pa, vb->ddr_id, bitmap);
		if (r) {
			hdr = r->hdr;
			if (--r->count <= 0) {
				gs_list_del(&r->link);
				GS_FREE(r);
			}
		}
		gsp_unlock(flags);
		if (!hdr)
			hdr = (void *)(unsigned long)vb->buf_header_addr;
		if (!hdr) {
			gsp_log(0, "buffer_free_func: pa %x was not reserved\n", vb->addr_pa);
			ret = -1;
			continue;
		}
		rr = ms_buf_free(hdr, (enum MS_TAG)bitmap);
		if (rr) {
			gsp_log(0, "ms_buf_free(%p, %#x): %d\n", hdr, bitmap, rr);
			ret = rr;
		}
	}
	return ret;
}

int gs_buf_alloc(void *job, int dir, void *binfo)
{
	(void)job;
	(void)dir;
	(void)binfo;
	/* the vendor build refuses it too */
	gsp_log(0, "buffer_alloc_func is not supported\n");
	return -1;
}

static struct gs_rb *rb_by_pa(unsigned int pa)
{
	struct gs_list *gl, *bl, *l;

	if (!pa)
		return NULL;	/* a variable-size buffer not allocated yet */

	gs_for_each(gl, &gs.vers) {
		struct gs_ver *v = gs_entry(gl, struct gs_ver, all);

		gs_for_each(bl, &v->bnodes) {
			struct gs_bnode *b = gs_entry(bl, struct gs_bnode, link);

			gs_for_each(l, &b->rbs) {
				struct gs_rb *rb = gs_entry(l, struct gs_rb, link);
				int i;

				for (i = 0; i < rb->info.count && i < EM_MAX_BUF_COUNT; i++)
					if (rb->info.buf[i].addr_pa == pa)
						return rb;
			}
		}
	}
	gs_for_each(l, &gs.orphans) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		if (rb->info.buf[0].addr_pa == pa)
			return rb;
	}
	return NULL;
}

/* the output run buffer behind binfo: a job's out_buf, else found by address */
static struct gs_rb *out_rb_of(struct video_bufinfo_t *bi)
{
	struct gs_job *j = job_of_locked(gs_entry(bi, struct gs_job, em.out_buf));

	if (j)
		return j->out;
	return rb_by_pa(bi->buf[0].addr_pa);
}

/*
 * buffer_realloc_func(&job->out_buf, jid): em's h26x/jpeg/datain
 * preprocess, the job's variable-size output has need_realloc_val set: the
 * real buffer the run buffer was only probed for (rb_alloc), in the slot
 * of its producer with the node's window, copied into the job's bufinfo.
 * A buffer the run buffer already has is kept (the vendor's
 * fn_sch_realloc_job_buffer_by_user -> allocate_real_buffer skips buffers
 * with an address). -1 when ms has none (the slot still has an
 * incomplete buffer, no room in or out of the layout).
 */
int gs_buf_realloc(void *binfo, int job_id)
{
	struct video_bufinfo_t *bi = binfo;
	struct gs_rb *rb;
	unsigned long flags;
	int i, ret = -1;

	if (!bi)
		return -1;
	gsp_lock(&flags);
	rb = out_rb_of(bi);
	if (!rb || !rb->var || !rb->bn || rb->dup_of)
		goto out;
	for (i = 0; i < rb->info.count && i < EM_MAX_BUF_COUNT; i++) {
		struct gs_pool *p = rb->bn->pool[i] ? rb->bn->pool[i] : rb->bn->pool[0];
		struct video_buf_t *vb = &rb->info.buf[i];
		/* the size the node asks for, not what the last buffer turned out to be */
		struct video_buf_t *tmpl = &rb->bn->info.buf[i];
		unsigned int win = tmpl->vari_win_size ? tmpl->vari_win_size : tmpl->size;
		unsigned char realloc = 1;	/* 0 would only probe */
		void *hdr;

		if (p->type == POOL_FIXED_SIZE || rb->hdr[i])
			continue;
		hdr = ms_varlen_buf_alloc(p->ms_pool, rb->producer, win, &realloc,
					  MS_USER_TOKEN(job_id, i), 0, MS_GS);
		if (!hdr)
			goto out;
		rb->hdr[i] = hdr;
		vb->addr_pa = ms_get_buf_pa(hdr);
		vb->addr_va = ms_get_buf_va(hdr);
		vb->ddr_id = ms_get_ddr_id(hdr);
		vb->buf_header_addr = (em_va_t)(unsigned long)hdr;
		vb->need_realloc_val = realloc;
		vb->size = win;
		if (i == 0)
			var_fragments(&rb->info, hdr);
	}
	/* the job keeps its own property pointers (buf[0]: the run buffer's) */
	for (i = 0; i < rb->info.count && i < EM_MAX_BUF_COUNT; i++) {
		bi->buf[i].addr_pa = rb->info.buf[i].addr_pa;
		bi->buf[i].addr_va = rb->info.buf[i].addr_va;
		bi->buf[i].ddr_id = rb->info.buf[i].ddr_id;
		bi->buf[i].buf_header_addr = rb->info.buf[i].buf_header_addr;
		bi->buf[i].need_realloc_val = rb->info.buf[i].need_realloc_val;
		bi->buf[i].size = rb->info.buf[i].size;
	}
	if (rb->info.count == 1) {
		void *prop = bi->buf[1].buf_prop.p;
		unsigned int max = bi->buf[1].buf_prop.max_p_num;

		bi->buf[1] = rb->info.buf[1];
		bi->buf[1].buf_prop.p = prop;
		bi->buf[1].buf_prop.max_p_num = max;
	}
	ret = 0;
out:
	gsp_unlock(flags);
	if (ret)
		gsp_log(0, "buffer_realloc_func (job %d) failed\n", job_id);
	return ret;
}

/*
 * buffer_complete_func: a variable-size output is done. The argument is
 * the address of unsigned int used[2] (bytes in buf[0], bytes that wrapped
 * into buf[1]) in this AHB build, handed to ms_varlen_buf_complete_sz()
 * (the older NBD build passed the used size itself).
 */
int gs_buf_complete(void *binfo, long used)
{
	struct video_bufinfo_t *bi = binfo;
	struct gs_rb *rb;
	unsigned long flags;
	void *pool = NULL, *hdr = NULL;
	unsigned int slot = 0;
	int fixed = 0;

	if (!bi || !used)
		return -1;
	gsp_lock(&flags);
	rb = out_rb_of(bi);
	if (rb && !rb->var)
		fixed = 1;
	if (rb && rb->var && rb->bn) {
		struct gs_pool *p = rb->bn->pool[0];

		pool = p ? p->ms_pool : NULL;
		hdr = rb_hdr(rb, 0);
		slot = rb->producer;
	}
	gsp_unlock(flags);
	if (fixed)
		return 0;	/* the vendor logs it and returns 0 */
	if (!pool || !hdr)
		return -1;
	/* AHB: used is the address of unsigned int used[2] */
	return ms_varlen_buf_complete_sz(pool, slot, hdr,
					 (const unsigned int *)(unsigned long)used) ? -2 : 0;
}

void *gs_va_to_pa(void *va)
{
	return ms_phy_address(va);
}

/* ---- the sch_* exports ---- */

int gs_no_stop(ENTITY_FD fd)
{
	int i;

	for (i = 0; i < GS_MAX_NO_STOP; i++)
		if (gs.no_stop[i].fd == fd)
			return gs.no_stop[i].enable != 0;
	return 0;
}

int sch_get_no_call_em_stop(ENTITY_FD entity_fd, unsigned int *p_enable)
{
	unsigned long flags;
	int i, ret = -1;

	if (!p_enable)
		return -1;
	gsp_lock(&flags);
	for (i = 0; i < GS_MAX_NO_STOP; i++)
		if (gs.no_stop[i].fd == entity_fd && entity_fd) {
			*p_enable = gs.no_stop[i].enable;
			ret = 0;
		}
	if (ret && gs_find_running_enode(entity_fd)) {
		*p_enable = 0;
		ret = 0;
	}
	gsp_unlock(flags);
	return ret;
}
GS_EXPORT(sch_get_no_call_em_stop);

int sch_set_no_call_em_stop(ENTITY_FD entity_fd, unsigned int *p_enable)
{
	unsigned long flags;
	int i, slot = -1;

	if (!p_enable || !entity_fd)
		return -1;
	gsp_lock(&flags);
	for (i = 0; i < GS_MAX_NO_STOP; i++) {
		if (gs.no_stop[i].fd == entity_fd) {
			slot = i;
			break;
		}
		if (slot < 0 && !gs.no_stop[i].fd)
			slot = i;
	}
	if (slot >= 0) {
		gs.no_stop[slot].fd = entity_fd;
		gs.no_stop[slot].enable = *p_enable ? 1 : 0;
	}
	gsp_unlock(flags);
	return slot >= 0 ? 0 : -1;
}
GS_EXPORT(sch_set_no_call_em_stop);

static int count_rbs(struct gs_bnode *b, unsigned long long bit)
{
	struct gs_list *l;
	int n = 0;

	gs_for_each(l, &b->rbs) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		if (rb->state == RB_OUT_WAIT || (rb->pending & bit))
			n++;
	}
	return n;
}

int sch_get_left_frames_by_entity(ENTITY_FD entity_fd, unsigned int *p_count)
{
	struct gs_enode *e;
	unsigned long flags;
	int n = 0, guard = 0, ret = 0;

	if (!p_count)
		return -1;
	gsp_lock(&flags);
	e = gs_find_running_enode(entity_fd);
	if (!e)
		ret = -1;
	else if (!e->in)
		ret = -2;
	while (!ret && e && e->in && e->dst_idx >= 0 && guard++ < 64) {
		n += count_rbs(e->in, BIT64(e->dst_idx));
		e = e->in->nsrc ? e->in->src[0] : NULL;
		if (e && e->in == e->out)
			break;
	}
	gsp_unlock(flags);
	if (!ret)
		*p_count = (unsigned int)n;
	return ret;
}
GS_EXPORT(sch_get_left_frames_by_entity);

int sch_get_done_frames_by_entity(ENTITY_FD entity_fd, ENTITY_FD path_fd, unsigned int *p_count)
{
	struct gs_enode *e;
	unsigned long flags;
	int n = 0, guard = 0, ret = 0, i;

	if (!p_count)
		return -1;
	gsp_lock(&flags);
	e = gs_find_running_enode(entity_fd);
	if (!e)
		ret = -1;
	else if (!e->out)
		ret = -2;
	while (!ret && e && e->out && guard++ < 64) {
		struct gs_bnode *b = e->out;
		struct gs_enode *next = NULL;
		unsigned long long all = ~0ULL;

		n += count_rbs(b, all);
		for (i = 0; i < b->ndst; i++)
			if (b->dst[i] != e && (!path_fd || b->dst[i]->fd == path_fd)) {
				next = b->dst[i];
				break;
			}
		if (!next)
			for (i = 0; i < b->ndst; i++)
				if (b->dst[i] != e) {
					next = b->dst[i];
					break;
				}
		e = next;
	}
	gsp_unlock(flags);
	if (!ret)
		*p_count = (unsigned int)n;
	return ret;
}
GS_EXPORT(sch_get_done_frames_by_entity);

int sch_get_head_buf_cnt_by_entity(ENTITY_FD entity_fd, unsigned int *p_count)
{
	struct gs_enode *e;
	unsigned long flags;
	int guard = 0, ret = -2;

	if (!p_count)
		return -1;
	gsp_lock(&flags);
	e = gs_find_running_enode(entity_fd);
	while (e && e->in && e->in->nsrc && e->in->src[0] != e && guard++ < 64)
		e = e->in->src[0];
	if (e && e->out) {
		*p_count = (unsigned int)e->out->nrb;
		ret = 0;
	}
	gsp_unlock(flags);
	return ret;
}
GS_EXPORT(sch_get_head_buf_cnt_by_entity);

int sch_get_var_allocate_count_by_entity(ENTITY_FD entity_fd, unsigned int *p_count)
{
	struct gs_enode *e;
	unsigned long flags;
	int ret = -1, n = 0;

	if (!p_count)
		return -1;
	gsp_lock(&flags);
	e = gs_find_running_enode(entity_fd);
	if (e && e->out) {
		struct gs_pool *p = e->out->pool[0];

		/*
		 * the buffers ms has out in the entity's slot (vendor: the
		 * same question to ms): queued jobs hold none until started
		 */
		if (p && p->type != POOL_FIXED_SIZE)
			n = ms_varlen_get_usedbuf_counter(p->ms_pool, (unsigned int)entity_fd);
		*p_count = n > 0 ? (unsigned int)n : 0;
		ret = n < 0 ? -1 : 0;
	}
	gsp_unlock(flags);
	return ret;
}
GS_EXPORT(sch_get_var_allocate_count_by_entity);

int sch_check_job_schduler(ENTITY_FD entity_fd)
{
	struct gs_enode *e;
	unsigned long flags;
	int ret = -1;

	gsp_lock(&flags);
	e = gs_find_running_enode(entity_fd);
	if (e) {
		ret = 0;
		if (e->jobs && (int)(gsp_jiffies() - e->oldest_jiffies) > GS_JOB_STUCK_MS) {
			gsp_log(0, "fd %x (%s): a job is out for %d ms\n", e->fd, e->name,
				(int)(gsp_jiffies() - e->oldest_jiffies));
			ret = -1;
		}
	}
	gsp_unlock(flags);
	return ret;
}
GS_EXPORT(sch_check_job_schduler);

unsigned int sch_find_buffer_by_fd(ENTITY_FD entity_fd, int in_out, int buf_idx,
				   unsigned int *p_buf_size,
				   struct video_properties_t *p_buf_property,
				   unsigned long long *p_frame_time)
{
	struct gs_rb *best = NULL;
	struct gs_enode *e;
	struct gs_bnode *b;
	struct gs_list *l;
	unsigned long flags;
	unsigned int pa = 0;
	unsigned int i;

	if (buf_idx < 0 || buf_idx >= EM_MAX_BUF_COUNT)
		return 0;
	gsp_lock(&flags);
	e = gs_find_running_enode(entity_fd);
	b = e ? (in_out == GS_SCH_IN ? e->in : e->out) : NULL;
	if (b)
		gs_for_each(l, &b->rbs) {
			struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

			if (rb->state == RB_READY && (!best || rb->seq > best->seq))
				best = rb;
		}
	if (best && buf_idx < best->info.count) {
		pa = best->info.buf[buf_idx].addr_pa;
		if (p_buf_size)
			*p_buf_size = best->info.buf[buf_idx].size;
		if (p_frame_time)
			*p_frame_time = best->frame_time;
		if (p_buf_property && p_buf_property->p) {
			struct video_property_t *dst = p_buf_property->p;

			for (i = 0; i < p_buf_property->max_p_num && i < GS_PROPS; i++) {
				dst[i] = best->prop[i];
				if (!best->prop[i].id)
					break;
			}
		}
	}
	gsp_unlock(flags);
	return pa;
}
GS_EXPORT(sch_find_buffer_by_fd);

unsigned int sch_set_reserve_tag(unsigned int addr_pa, int is_set)
{
	unsigned long flags;
	struct gs_rb *rb;
	unsigned int ret = 0;

	gsp_lock(&flags);
	rb = addr_pa ? rb_by_pa(addr_pa) : NULL;
	if (!rb) {
		ret = 0xffffffff;
	} else if (is_set) {
		if (rb->tagged)
			ret = 1;
		rb->tagged = 1;
	} else {
		rb->tagged = 0;
		if (!rb->bn) {
			/* left over from a finished version */
			rb_free(rb);
		} else {
			rb_maybe_free(rb);
		}
	}
	gsp_unlock(flags);
	return ret;
}
GS_EXPORT(sch_set_reserve_tag);

int sch_reset_entity(ENTITY_FD entity_fd, int is_downstream_all)
{
	struct gs_enode *e;
	unsigned long flags;
	int i;

	gsp_lock(&flags);
	e = gs_find_running_enode(entity_fd);
	if (!e) {
		gsp_unlock(flags);
		return -1;
	}
	if (!gs_no_stop(e->fd))
		gs_queue_action_locked(ACT_STOP, e->fd, NULL, NULL);
	if (is_downstream_all && e->out)
		for (i = 0; i < e->out->ndst; i++) {
			struct gs_enode *d = e->out->dst[i];

			if (d != e && !gs_no_stop(d->fd))
				gs_queue_action_locked(ACT_STOP, d->fd, NULL, NULL);
		}
	gsp_unlock(flags);
	gs_drain();
	return 0;
}
GS_EXPORT(sch_reset_entity);

int sch_get_timesync_ongoing_version(GRAPH_HDL graph, ENTITY_FD clock_fd, int *p_ver_no)
{
	unsigned long flags;
	struct gs_list *l;
	int found = 0, ver_no = 0;

	gsp_lock(&flags);
	gs_for_each(l, &gs.jobs) {
		struct gs_job *j = gs_entry(l, struct gs_job, link);
		struct gs_enode *e = j->en;

		if (!(e->flags & EN_FLOW_BY_TICK) || (void *)e->ver->graph != graph)
			continue;
		if (clock_fd && e->clk && e->clk->fd != clock_fd)
			continue;
		ver_no = e->ver->ver_no;
		found = 1;
	}
	gsp_unlock(flags);
	if (p_ver_no)
		*p_ver_no = ver_no;
	return found;
}
GS_EXPORT(sch_get_timesync_ongoing_version);

unsigned long long sch_query_current_tick_time(ENTITY_FD entity_fd)
{
	unsigned long long t = 0;
	unsigned long flags;
	int i;

	gsp_lock(&flags);
	for (i = 0; i < GS_MAX_CLOCKS; i++)
		if (clk_active(&gs.clk[i]) && gs.clk[i].fd == entity_fd)
			t = gs.clk[i].time_ms;
	gsp_unlock(flags);
	return t;
}
GS_EXPORT(sch_query_current_tick_time);
