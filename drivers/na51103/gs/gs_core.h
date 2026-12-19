/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_gs core: graphs, versions, entity and buffer nodes, pools and
 * layouts, apply lists (gs_graph.c), run buffers, jobs and the scheduler
 * (gs_sched.c), text output (gs_show.c). These files build in the kernel
 * and on the host (tests/gs_test.c); gs_main.c adds the kernel services
 * (locks, timers, work, /dev/gs, /proc) and the module.
 *
 * The core calls em and ms through their exported API (em_putjob,
 * em_stopjob, ms_fixed_buf_alloc, ...); the host test provides fakes of
 * those functions. Kernel services the core needs are the gsp_* hooks.
 *
 * Locking: gs_api_lock (a mutex) serialises the graph-building API (vpd,
 * process context); gs_lock (a spinlock, interrupts off) protects the run
 * state: what the scheduler and the em callbacks touch. Graph versions are
 * only seen by the scheduler once applied, and are switched under both.
 * em_putjob/em_stopjob are called with neither lock held (gs_drain()).
 */
#ifndef GS_CORE_H
#define GS_CORE_H

#ifndef HOST_TEST
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/kernel.h>
#define GS_ZALLOC(sz)		kzalloc(sz, GFP_ATOMIC)
#define GS_ZALLOC_SLEEP(sz)	kzalloc(sz, GFP_KERNEL)
#define GS_FREE(p)		kfree(p)
#else
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
void *gs_host_zalloc(size_t sz);
void gs_host_free(void *p);
#define GS_ZALLOC(sz)		gs_host_zalloc(sz)
#define GS_ZALLOC_SLEEP(sz)	gs_host_zalloc(sz)
#define GS_FREE(p)		gs_host_free(p)
#ifndef __KERNEL__
#define __KERNEL__		/* the em/ms/gs prototypes */
#endif
#endif

#include <kflow_common/em.h>
#include <kflow_common/ms.h>
#include <kflow_common/gs.h>
#include <kflow_common/gs_ioctl.h>

/* ---- lists ---- */

struct gs_list {
	struct gs_list *next, *prev;
};

static inline void gs_list_init(struct gs_list *l)
{
	l->next = l;
	l->prev = l;
}

static inline int gs_list_empty(const struct gs_list *h)
{
	return h->next == h;
}

static inline void gs_list_add_tail(struct gs_list *l, struct gs_list *h)
{
	l->prev = h->prev;
	l->next = h;
	h->prev->next = l;
	h->prev = l;
}

static inline void gs_list_del(struct gs_list *l)
{
	l->prev->next = l->next;
	l->next->prev = l->prev;
	gs_list_init(l);
}

#define gs_entry(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#define gs_for_each(pos, head) \
	for (pos = (head)->next; pos != (head); pos = pos->next)
#define gs_for_each_safe(pos, n, head) \
	for (pos = (head)->next, n = pos->next; pos != (head); pos = n, n = pos->next)

/* ---- limits, magics ---- */

#define GS_NAME_LEN		(GS_MAX_NAME_LEN + 1)
#define GS_MAX_PARALLEL		64	/* src/dst entity nodes of one buffer node */
#define GS_LAYOUT_ITEMS		96	/* the XM build's MAX_LAYOUT_ITEM_COUNT */
#define GS_DEF_BUF_COUNT	4	/* run buffers of a buffer node, unless set */
#define GS_PROPS		MAX_PROCESS_PROPERTIES
#define GS_VER_FINISH_MS	3500	/* the vendor's TEST_VER_FINISH_DURATION */
#define GS_JOB_STUCK_MS		3000
#define GS_RETRY_MS		10	/* service period while something waits */
#define GS_MAX_CLOCKS		8	/* the vendor's MAX_REF_CLOCK_CNT */
#define GS_MAX_NO_STOP		64
#define GS_GROUP_TIMEOUT_MS	1000	/* fn_group_job_checker: a group put with whoever came */
#define GS_COPY_TIMEOUT_MS	200	/* a frame copy given up: its chain goes without it */

#define GS_GRAPH_MAGIC		0x9A8F91E5	/* the vendor's values */
#define GS_VER_MAGIC		0xBB3BAE59
#define GS_POOL_MAGIC		0x583DE109
#define GS_LAYOUT_MAGIC		0x5DE6B333
#define GS_APL_MAGIC		0x7332A9B7
#define GS_CLK_MAGIC		0x21D55551
#define GS_RB_MAGIC		0x6C11B6D3
#define GS_JOB_MAGIC		0x4D63405B

/* entity node flags (gs_set_entity_mode and friends) */
#define EN_FLOW_BY_TICK		(1 << 0)
#define EN_ACCEPT_DIFF_VER	(1 << 1)
#define EN_NOT_CARE_CB_FAIL	(1 << 2)
#define EN_NON_BLOCKING		(1 << 3)
#define EN_STOP_WHEN_APPLY	(1 << 4)
#define EN_NEED_INBUF		(1 << 5)
#define EN_HIGH_PRIO		(1 << 6)
#define EN_TICK_ONE_JOB		(1 << 7)
#define EN_LOW_FRAMERATE	(1 << 8)
#define EN_SEQ_FIRST		(1 << 9)
#define EN_SEQ_LAST		(1 << 10)
#define EN_NEED_TWO_JOB		(1 << 11)
#define EN_TIMESTAMP_FILLER	(1 << 12)	/* gs_set_flow_ratio(METHOD_BY_TIMESTAMP) on the head */
#define EN_REF_CLOCK		(1 << 13)	/* gs_set_reference_clock */
#define EN_GROUP		(1 << 14)	/* gs_set_entity_group_action */
#define EN_ONSITE		(1 << 15)	/* in and out buffer node are the same */

/* graph version states */
#define VS_IDLE			0	/* built, not applied */
#define VS_RUNNING		1	/* the graph's current version */
#define VS_STOPPING		2	/* replaced; waiting for its jobs */
#define VS_FINISHED		3	/* replaced and done */

/* run buffer states */
#define RB_OUT_WAIT		0	/* allocated, the producer's job runs */
#define RB_READY		1	/* produced, waiting for consumers */

/* ---- structures ---- */

struct gs_graph;
struct gs_ver;
struct gs_enode;
struct gs_bnode;
struct gs_apl;

struct gs_layout {
	unsigned int magic;
	int type;			/* POOL_FIXED_SIZE, POOL_VAR_SIZE */
	int hybridid;			/* 0: alone; 1..6: changed with its hybrid group */
	struct {
		int valid;
		unsigned int size;
		unsigned int count_or_id;	/* fixed: count; var: slot (entity fd) */
		unsigned int win_size;
	} item[GS_LAYOUT_ITEMS];
	struct gs_pool *pool;
};

struct gs_pool {
	unsigned int magic;
	struct gs_list link;		/* gs.pools */
	char name[GS_NAME_LEN];
	int type;			/* POOL_FIXED_SIZE, POOL_VAR_SIZE */
	unsigned int size;
	unsigned int ddr;
	int option;
	int flag;
	void *ms_pool;
	struct gs_pool *agent;		/* first pool of its hybrid group */
	int hybrid_count;		/* pools of the group (on the agent) */
	struct gs_layout *layout;
	int layout_modified;
	int last_notify_ver;
	int users;			/* buffer nodes using it */
};

/*
 * What a frame of a display's input (a keep-frame buffer node, see
 * gs_sched.c) shows of one of its sources: the picture (its run buffer's
 * id + 1; 0 nothing known) and when it was drawn (gsp_jiffies()).
 */
struct gs_stamp {
	unsigned int pic;
	unsigned int ms;
};

struct gs_rb {				/* a run buffer: one frame of a buffer node */
	unsigned int magic;
	struct gs_list link;		/* bn->rbs, or gs.orphans */
	struct gs_bnode *bn;
	struct gs_ver *ver;
	unsigned int id;
	unsigned int seq;		/* order of production in bn */
	int state;			/* RB_* */
	unsigned long long pending;	/* consumers (dst index bits) still to take it */
	int users;			/* jobs holding it as input, and display keeps */
	int keeps;			/* of users: flow-by-tick nodes keeping it to repeat */
	int tagged;			/* sch_set_reserve_tag */
	int var;			/* from a variable-size pool */
	ENTITY_FD producer;
	int producer_onsite;
	struct gs_rb *dup_of;		/* on-site entity: the input it works on */
	/*
	 * Producers (bn->src indices) that claimed this frame while RB_OUT_WAIT,
	 * and their jobs not called back yet: several sources of one buffer
	 * node write into the same frame (the vendor's acquire_run_buffer type
	 * 2), e.g. a display's video windows; it is READY when the last is done.
	 */
	unsigned long long prod_mask;
	int prod_jobs;
	int prod_ok;			/* one of them succeeded */
	unsigned long long frame_time;	/* ms */
	/*
	 * keep-frame buffer node: what the frame shows of each source
	 * (bn->src index), the frame it starts as a copy of (held until
	 * the copy is done or dropped), and a copy running into it (no
	 * source joins the frame meanwhile)
	 */
	struct gs_stamp *stamp;
	int nstamp;
	struct gs_rb *copy_src;
	int copying;
	void *hdr[EM_MAX_BUF_COUNT];	/* ms buffer headers */
	struct video_bufinfo_t info;
	struct video_property_t prop[GS_PROPS];
};

struct gs_job {
	struct video_entity_job_t em;	/* first: em hands this pointer back */
	unsigned int magic;
	struct gs_list link;		/* gs.jobs */
	struct gs_enode *en;
	struct gs_rb *in, *out;
	unsigned int jiffies;
	int repeat;
	struct video_property_t in_p[GS_PROPS];
	struct video_property_t out_p[GS_PROPS];
};

struct gs_clk {				/* a reference clock (gs_set_reference_clock) */
	unsigned int magic;
	int used;
	ENTITY_FD fd;
	struct gs_ver *ver;
	int fps;
	int sim;			/* em_register_clock failed: gs ticks it */
	int registered;
	unsigned long long time_ms;	/* tick time */
	unsigned long long next_ms;	/* sim: next tick */
	unsigned int ticks;
	/*
	 * entity clock (video_process_tick, e.g. every display frame): gs
	 * ticks at fps of it, as the vendor's fn_entity_clock_tick
	 */
	int ent_seen;			/* ent_last is set */
	unsigned int ent_last;		/* the entity's time of its last report (ms) */
	unsigned int ent_acc;		/* ms * fps since the last gs tick */
	unsigned int ent_calls;
};

struct gs_counters {
	unsigned int putjob, cb_succ, cb_fail, dircb, skip, repeat, nobuf, pj_fail;
	unsigned int tick, tick_wait, tick_drop;	/* ticks done; passes a due tick waited; dropped */
	unsigned int kept;		/* ticks without a job: the display's frame shows the picture */
};

struct gs_enode {
	struct gs_list link;		/* ver->enodes */
	struct gs_ver *ver;
	ENTITY_FD fd;
	char name[GS_NAME_LEN];
	struct gs_bnode *in, *out;
	int dst_idx;			/* index among in->dst */
	int src_idx;			/* index among out->src */
	int ratio_in, ratio_out, ratio_acc;
	unsigned int flags;		/* EN_* */
	int status;			/* ENODE_* */
	unsigned int group_id;
	int group_prio;
	int clk_fps;			/* gs_set_reference_clock */
	struct gs_clk *clk;		/* the clock that ticks this node */
	int jobs;			/* put to the entity, not called back */
	int blocked;			/* waits for a buffer */
	int pj_error;			/* em refused a job: wait for the service tick */
	int tick_due;			/* a tick arrived for this node, not done yet */
	int grp_turn;			/* group member: had its turn in this scheduling run */
	unsigned int oldest_jiffies;
	struct gs_rb *keep;		/* flow-by-tick: last frame, repeated */
	/* keep-frame window: where it draws in the display's frame (dst_xy, dst_dim), w 0 unknown */
	unsigned int kf_x, kf_y, kf_w, kf_h;
	struct gs_counters cnt;
};

struct gs_bnode {
	struct gs_list link;		/* ver->bnodes */
	struct gs_ver *ver;
	char name[GS_NAME_LEN];
	struct video_bufinfo_t info;	/* template from gs_add_link */
	struct gs_pool *pool[EM_MAX_BUF_COUNT];
	int max_cnt, min_cnt, real_cnt;	/* gs_set_buffer_count */
	struct gs_enode *src[GS_MAX_PARALLEL];
	int nsrc;
	struct gs_enode *dst[GS_MAX_PARALLEL];
	int ndst;
	unsigned long long onsite_mask;	/* dst indices of on-site entity nodes */
	/*
	 * keep-frame (a display's input whose sources are its windows, see
	 * gs_sched.c): a frame starts as a copy of the newest one done, and
	 * a window whose picture that shows has no job
	 */
	int kf;
	/* the windows' frame (their jobs' properties): dst_bg_dim, dst_fmt, bytes; 0 unknown */
	unsigned int kf_bg_w, kf_bg_h, kf_fmt, kf_bytes;
	int kf_no_rects;		/* a window writes a second picture (dst_dim2): copy whole */
	struct gs_list rbs;		/* alive run buffers, in production order */
	int nrb;
	int nbuf;			/* those with a buffer of their own (not on-site copies) */
	unsigned int seq;
};

struct gs_ver {
	unsigned int magic;
	struct gs_list link;		/* graph->vers */
	struct gs_list all;		/* gs.vers */
	int id;
	int ver_no;
	char name[GS_NAME_LEN];
	struct gs_graph *graph;
	struct gs_list enodes, bnodes;
	int nenode;
	struct gs_apl *apl;
	int state;			/* VS_* */
	int jobs;			/* jobs at entities */
	int rbs;			/* alive run buffers */
	int notify_pending;
	unsigned int stop_jiffies;
	unsigned int apply_id;
};

struct gs_graph {
	unsigned int magic;
	struct gs_list link;		/* gs.graphs */
	char name[GS_NAME_LEN];
	fn_graph_notify_t notify;
	void *priv;
	struct gs_list vers;
	struct gs_ver *curr, *prev;
	int dirty;			/* a job of it came back or its clock ticked: schedule it */
	unsigned int runs;		/* scheduling passes over it */
};

/*
 * A group's jobs for one shared output frame (the vendor's group struct:
 * bmp_group / bmp_total, the Nth flush): put to em as one chain once every
 * member had its turn, or GS_GROUP_TIMEOUT_MS after the first job.
 */
struct gs_grp {
	struct gs_list link;		/* gs.groups */
	struct gs_ver *ver;
	unsigned int id;		/* group_id */
	struct gs_bnode *bn;		/* the members' output buffer node */
	struct gs_rb *out;		/* the frame they write */
	struct gs_job *root;		/* the chain, higher group priority first */
	unsigned long long have;	/* members (group indices) with a job in it */
	unsigned long long turned;	/* members that had their turn without one */
	unsigned long long first_ms;
};

struct gs_apl {
	unsigned int magic;
	struct gs_list link;		/* gs.apls */
	int nver;
	struct gs_ver *ver[64];
	int applying;
};

/* an em buffer reservation (buffer_reserve_func) not freed yet */
struct gs_resv {
	struct gs_list link;
	unsigned int pa;
	unsigned int ddr;
	void *hdr;
	unsigned int tag;
	int count;
};

/* deferred actions, run by gs_drain() without locks */
#define ACT_PUTJOB		1
#define ACT_STOP		2
#define ACT_CLOCK		3	/* register (or clear) a clock */
#define ACT_COPY		4	/* start a frame copy, then put its chain */

/*
 * A keep-frame frame's copy of the frame shown (gsp_frame_copy): seg[] the
 * buffers of the frame, physical addresses. The chain writing into dst is
 * put when it is done (gs_copy_done).
 */
#define GS_COPY_SEGS		32	/* blocks of one copy; more: the frame whole */

struct gs_copy {
	struct gs_list link;		/* gs.copies, until done or given up */
	unsigned long long start_ms;
	int abandoned;			/* given up: the chain went without it */
	struct gs_job *root;
	struct gs_rb *dst, *src;
	int rects;			/* the kept windows' blocks, not the frame whole */
	unsigned long long bytes;
	int n;
	/* height 0: width bytes linear; else a block of width bytes x height lines */
	struct {
		unsigned int dst_pa, src_pa, width, height, lineoffset;
	} seg[GS_COPY_SEGS];
};

struct gs_action {
	struct gs_list link;
	int type;
	ENTITY_FD fd;
	struct gs_job *job;
	struct gs_clk *clk;
	struct gs_copy *copy;
};

struct gs_state {
	int inited;
	struct gs_list graphs, vers, pools, apls, jobs, orphans, actions, resvs, groups, copies;
	int next_ver_id;
	unsigned int next_job_id, next_rb_id, apply_id;
	int draining;
	int kicking, kick_again;	/* gs_kick() running on some CPU; go round once more */
	int sched_all;			/* the next scheduling run takes every graph */
	int notify_wanted;		/* a version became notify_pending */
	struct gs_clk clk[GS_MAX_CLOCKS];
	struct {
		ENTITY_FD fd;
		unsigned int enable;
	} no_stop[GS_MAX_NO_STOP];
	gs_preset_frame_t preset;
	/* config (/proc/videograph/gs/config) */
	int group_timer_delay, waitbuf_timeout, timesync_adjust;
	int apply_timeout_ms;
	/* totals */
	unsigned int jobs_live, rbs_live, alloc_fail, putjob_fail, notified, forced;
	unsigned int grp_put, grp_timeout;	/* group chains put; of them, after the timeout */
	/* keep-frame: frames copied (of them as window blocks), copies that failed, frames needing none */
	unsigned int kf_copies, kf_rect_copies, kf_copy_fail, kf_nocopy;
	int kf_fail_run, kf_dead;	/* copies failed in a row; the engine given up: off */
	unsigned long long kf_bytes;	/* copied */
};

extern struct gs_state gs;

/* ---- kernel services (gs_main.c, or the host test) ---- */

void gsp_lock(unsigned long *flags);
void gsp_unlock(unsigned long flags);
void gsp_api_lock(void);
void gsp_api_unlock(void);
unsigned int gsp_jiffies(void);			/* ms-based tick count */
unsigned long long gsp_now_ms(void);
void gsp_wake_notify(void);			/* deliver graph notifications soon */
void gsp_service_later(unsigned int ms);	/* call gs_service() in ms (or sooner) */
void gsp_module_hold(int get);			/* a module reference: jobs at entities */
void gsp_log(int level, const char *fmt, ...);	/* 0 errors, 1 flow, 2 detail */
/*
 * keep-frame: on (module parameter) and an engine to copy frames with;
 * a window drawn again after this many ms without a new picture (0 never)
 */
int gsp_keep_frame(void);
unsigned int gsp_keep_refresh_ms(void);
/*
 * Start copying c->seg[] (any context, no gs lock held). 0: started,
 * gs_copy_done(c, ok) follows from any context; < 0: not started.
 */
int gsp_frame_copy(struct gs_copy *c);
void gsp_kick_soon(void);			/* gs_kick_dirty() from a work item */

/* ---- gs_graph.c ---- */

struct gs_ver *gs_ver_by_id(int id);
struct gs_enode *gs_find_enode(struct gs_ver *v, ENTITY_FD fd);
struct gs_bnode *gs_find_bnode(struct gs_ver *v, const char *name);
struct gs_enode *gs_find_running_enode(ENTITY_FD fd);
int gs_pool_valid(struct gs_pool *p);
int gs_change_layouts(struct gs_pool *pools[], int n, int ver);
void gs_core_init(void);
void gs_core_exit(void);

/* ---- gs_sched.c ---- */

void gs_kick(void);				/* schedule and run the actions */
void gs_drain(void);
void gs_sched_locked(void);
void gs_ver_switch_locked(struct gs_ver *old, struct gs_ver *nv);
void gs_ver_check_finished_locked(struct gs_ver *v);
void gs_deliver_notifications(void);
void gs_service(void);				/* retries, sim clocks, apply timeouts */
int gs_job_callback(void *job);			/* the jobs' src_callback */
void gs_copy_done(struct gs_copy *c, int ok);	/* a gsp_frame_copy() finished */
void gs_kick_dirty(void);			/* a scheduling run over the graphs that changed */
int gs_clock_tick(void *clk, unsigned int last_jiffies, void *last_job);
int gs_buf_reserve(void *job, int index, int dir, unsigned int bitmap);
int gs_buf_free(void *binfo, int index, unsigned int bitmap);
int gs_buf_alloc(void *job, int dir, void *binfo);
int gs_buf_realloc(void *binfo, int job_id);
int gs_buf_complete(void *binfo, long used_size);
void *gs_va_to_pa(void *va);
struct gs_clk *gs_clk_get_locked(ENTITY_FD fd, struct gs_ver *v, int fps);
void gs_clk_put_locked(struct gs_clk *c);
int gs_no_stop(ENTITY_FD fd);
void gs_queue_action_locked(int type, ENTITY_FD fd, struct gs_job *job, struct gs_clk *clk);

/* ---- gs_show.c ---- */

struct gs_out {
	void (*put)(struct gs_out *o, const char *s);
	void *priv;
};
/* gs_show_graph() modes besides MODE_*: echo pool/ratio/group/info > /proc/videograph/graph */
#define GRAPH_INFO_POOL_MODE	10
#define GRAPH_INFO_RATIO_MODE	11
#define GRAPH_INFO_GROUP_MODE	12
#define GRAPH_INFO_INFO_MODE	13

void gs_printf(struct gs_out *o, const char *fmt, ...);
void gs_show_graph(struct gs_out *o, int mode);
void gs_show_sch(struct gs_out *o);
void gs_show_stat(struct gs_out *o);
void gs_show_left_frames(struct gs_out *o, const char *entity_name);

/* the scheduler exports (XM build prototypes; also in gs.h) */
#ifndef HOST_TEST
/* gs_main.c: registers gs's em buffer operations while the module runs */
void gs_em_ops_attach(void);
#endif

#endif /* GS_CORE_H */
