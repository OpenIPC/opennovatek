// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_gs: graph building, pools and layouts, apply and
 * version switch with notifications, the scheduler (head jobs, passing
 * frames downstream, flow ratio, buffer counts, pool exhaustion, groups,
 * entity modes, reference clock ticks), em's buffer operations and the
 * sch_* exports, against a fake em (records jobs, the test completes them)
 * and a fake ms (pools of fixed-address buffers with per-tag references).
 */
#include "host.h"
#include <stdarg.h>
#include <unistd.h>

static int live_allocs;

void *gs_host_zalloc(size_t sz)
{
	void *p = calloc(1, sz);

	if (p)
		live_allocs++;
	return p;
}

void gs_host_free(void *p)
{
	if (p)
		live_allocs--;
	free(p);
}

#include "../gs/gs_graph.c"
#include "../gs/gs_sched.c"
#include "../gs/gs_show.c"

/* ---- kernel services ---- */

static int lock_depth, api_depth, lock_errors;
static unsigned long long now_ms = 1000;
static int notify_wakes, service_requests, verbose;

void gsp_lock(unsigned long *flags)
{
	*flags = 0;
	if (lock_depth++)
		lock_errors++;
}

void gsp_unlock(unsigned long flags)
{
	(void)flags;
	if (--lock_depth)
		lock_errors++;
}

void gsp_api_lock(void)
{
	if (api_depth++)
		lock_errors++;
}

void gsp_api_unlock(void)
{
	api_depth--;
}

unsigned int gsp_jiffies(void)
{
	return (unsigned int)now_ms;
}

unsigned long long gsp_now_ms(void)
{
	return now_ms;
}

void gsp_wake_notify(void)
{
	notify_wakes++;
}

static int module_refs;

void gsp_module_hold(int get)
{
	module_refs += get ? 1 : -1;
	CHECK(module_refs >= 0);
}

static unsigned int service_last_ms;

void gsp_service_later(unsigned int ms)
{
	service_requests++;
	service_last_ms = ms;
}

void gsp_log(int level, const char *fmt, ...)
{
	va_list ap;

	if (!verbose && level)
		return;
	va_start(ap, fmt);
	if (verbose)
		vfprintf(stderr, fmt, ap);
	va_end(ap);
}

/* ---- keep-frame: the copy engine (the test finishes copies with gs_copy_done) ---- */

static int keep_on, copy_ret;
static unsigned int keep_refresh;
static struct gs_copy *copyq[8];
static int ncopyq;

int gsp_keep_frame(void)
{
	return keep_on;
}

unsigned int gsp_keep_refresh_ms(void)
{
	return keep_refresh;
}

int gsp_frame_copy(struct gs_copy *c)
{
	CHECK_EQ(lock_depth, 0);
	if (copy_ret < 0)
		return copy_ret;
	CHECK(ncopyq < 8);
	copyq[ncopyq++] = c;
	return 0;
}

void gsp_kick_soon(void)
{
	CHECK_EQ(lock_depth, 0);
	gs_kick_dirty();		/* the kernel's work item, at once */
}

/* the oldest copy the engine has, done (ok) or failed */
static void copy_finish(int ok)
{
	struct gs_copy *c;
	int i;

	CHECK(ncopyq > 0);
	c = copyq[0];
	for (i = 1; i < ncopyq; i++)
		copyq[i - 1] = copyq[i];
	ncopyq--;
	gs_copy_done(c, ok);
}

/* ---- fake em ---- */

#define CAP_FD		EM_FD(TYPE_CAPTURE, 0, 0, 1)
#define ENC_FD		EM_FD(TYPE_H26X_ENC, 0, 0, 1)
#define ENC2_FD		EM_FD(TYPE_H26X_ENC, 0, 0, 2)
#define VPE_FD		EM_FD(TYPE_VPE, 0, 0, 1)
#define VPE2_FD		EM_FD(TYPE_VPE, 0, 0, 2)
#define VPE3_FD		EM_FD(TYPE_VPE, 0, 0, 3)
#define CAP2_FD		EM_FD(TYPE_CAPTURE, 0, 0, 2)
#define CAP3_FD		EM_FD(TYPE_CAPTURE, 0, 0, 3)
#define DISP_FD		EM_FD(TYPE_DISPLAY0, 0, 0, 0)
#define OSG_FD		EM_FD(TYPE_OSG, 0, 0, 1)
#define BAD_FD		EM_FD(TYPE_DI, 0, 0, 9)

#define MAXQ		256
static struct video_entity_job_t *putq[MAXQ];	/* chains put, not completed */
static int nputq, putjob_calls, putjob_fail_next;
static ENTITY_FD stops[64];
static int nstops;
static int clock_ret = -1;
static void *clocks[16];
static ENTITY_FD clock_fds[16];
static int nclocks;

int em_fd_exist(int fd)
{
	return (unsigned int)fd != BAD_FD;
}

int em_query_entity_name(int fd, char *name, int n)
{
	const char *s = "?";

	switch (EM_FD_TYPE(fd)) {
	case TYPE_CAPTURE: s = "vcap"; break;
	case TYPE_H26X_ENC: s = "h26x"; break;
	case TYPE_VPE: s = "vpe"; break;
	case TYPE_DISPLAY0: s = "lcd0"; break;
	case TYPE_OSG: s = "osg"; break;
	}
	snprintf(name, (size_t)n, "%s", s);
	return 0;
}

int em_putjob(struct video_entity_job_t *job)
{
	putjob_calls++;
	if (putjob_fail_next) {
		putjob_fail_next--;
		return -1;
	}
	if (nputq < MAXQ)
		putq[nputq++] = job;
	return 0;
}

int em_stopjob(int fd)
{
	if (nstops < 64)
		stops[nstops++] = (ENTITY_FD)fd;
	return 0;
}

int em_register_clock(int fd, void *clk)
{
	if (nclocks < 16) {
		clock_fds[nclocks] = (ENTITY_FD)fd;
		clocks[nclocks++] = clk;
	}
	return clk ? clock_ret : 0;
}

/* the first queued chain whose root is fd */
static struct video_entity_job_t *find_job(ENTITY_FD fd)
{
	int i;

	for (i = 0; i < nputq; i++)
		if ((ENTITY_FD)putq[i]->fd == fd)
			return putq[i];
	return NULL;
}

static int count_jobs(ENTITY_FD fd)
{
	int i, n = 0;

	for (i = 0; i < nputq; i++)
		if ((ENTITY_FD)putq[i]->fd == fd)
			n++;
	return n;
}

/* the entity finishes a chain: em sets the status and calls src_callback */
static void complete(struct video_entity_job_t *root, int status)
{
	struct video_entity_job_t *j;
	int i;

	for (i = 0; i < nputq; i++)
		if (putq[i] == root) {
			putq[i] = putq[--nputq];
			break;
		}
	for (j = root; j; j = j->next_job)
		j->status = status;
	root->src_callback(root);
}

static int complete_fd(ENTITY_FD fd, int status)
{
	struct video_entity_job_t *j = find_job(fd);

	if (!j)
		return -1;
	complete(j, status);
	return 0;
}

/*
 * complete what is queued now, a few rounds: a running graph's heads get
 * new jobs as theirs finish, so this does not wait for an empty queue
 */
static void complete_all(void)
{
	struct video_entity_job_t *snap[MAXQ];
	int round, n, i, k;

	for (round = 0; round < 8 && nputq; round++) {
		n = nputq;
		memcpy(snap, putq, sizeof(snap[0]) * (size_t)n);
		for (i = 0; i < n; i++)
			for (k = 0; k < nputq; k++)
				if (putq[k] == snap[i]) {
					complete(snap[i], JOB_STATUS_FINISH);
					break;
				}
	}
}

/* ---- fake ms ---- */

#define NPOOL		8
#define NBUF		16
struct fbuf {
	int used;
	unsigned int tags;		/* MS_TAG bits holding it */
	int refs;			/* reservations */
	unsigned int pa;
	int pool;
	unsigned int size, pa2, size2;	/* varlen: what ms handed out (fragments) */
	unsigned int slot;		/* varlen: the slot (producer fd) */
	int incomplete;			/* varlen: not completed yet */
};
/* the next variable-size buffer: this much (0: as asked), split after split0 bytes */
static unsigned int var_give, var_split0;
/* varlen probes answered, real allocations refused (the slot had an incomplete buffer) */
static int var_probes, var_refused;
static struct fpool {
	int used;
	int type;
	unsigned int size;
	int nbuf;			/* buffers it can hand out */
	struct fbuf buf[NBUF];
	int layout_calls;
	int layout_n, layout_ver;
	unsigned int layout_size0, layout_nr0;
	int notified_ver;
	int completes;
} fp[NPOOL];
static int ms_create_fail, ms_free_errors, layout_call_pools;

static struct fpool *fpool_of(void *p)
{
	long i = (long)p - 1;

	return i >= 0 && i < NPOOL && fp[i].used ? &fp[i] : NULL;
}

int ms_pool_create(unsigned long ptrs[], int n, ms_pool_attribute_t *attr, int flags[], unsigned int start_pa)
{
	int i, k = 0;

	(void)flags;
	(void)start_pa;
	if (ms_create_fail)
		return -1;
	for (i = 0; i < n; i++) {
		while (k < NPOOL && fp[k].used)
			k++;
		if (k == NPOOL)
			return -1;
		memset(&fp[k], 0, sizeof(fp[k]));
		fp[k].used = 1;
		fp[k].type = attr[i].type;
		fp[k].size = attr[i].size;
		fp[k].nbuf = 8;
		fp[k].notified_ver = -1;
		ptrs[i] = k + 1;
	}
	return 0;
}

int ms_pool_destroy(ms_pool_t **pool)
{
	struct fpool *f = fpool_of(*pool);

	if (!f)
		return -1;
	f->used = 0;
	return 0;
}

static void *buf_alloc(struct fpool *f, int idx)
{
	int i;

	for (i = 0; i < f->nbuf; i++)
		if (!f->buf[i].used) {
			f->buf[i].used = 1;
			f->buf[i].tags = MS_GS;
			f->buf[i].slot = 0;
			f->buf[i].incomplete = 0;
			f->buf[i].pa = 0x10000000u + (unsigned int)idx * 0x1000000u + (unsigned int)i * 0x10000u;
			f->buf[i].pool = idx;
			return &f->buf[i];
		}
	return NULL;
}

void *ms_fixed_buf_alloc(ms_pool_t *pool, unsigned int size, const user_token_t user, char *name,
			 enum MS_TAG tag, unsigned int fd)
{
	struct fpool *f = fpool_of(pool);

	(void)size; (void)user; (void)name; (void)tag; (void)fd;
	return f ? buf_alloc(f, (int)(f - fp)) : NULL;
}

void *ms_varlen_buf_alloc(ms_pool_t *pool, unsigned int slot, unsigned int size,
			  unsigned char *need_realloc, const user_token_t user, int can_from_free,
			  enum MS_TAG tag)
{
	struct fpool *f = fpool_of(pool);
	struct fbuf *b;
	int i;

	(void)user; (void)can_from_free; (void)tag;
	if (!f || !size)
		return NULL;
	if (!*need_realloc) {		/* a probe: nothing allocated */
		var_probes++;
		*need_realloc = 1;
		return NULL;
	}
	/* as ms: one incomplete buffer per slot */
	for (i = 0; i < f->nbuf; i++)
		if (f->buf[i].used && f->buf[i].slot == slot && f->buf[i].incomplete) {
			var_refused++;
			return NULL;
		}
	b = buf_alloc(f, (int)(f - fp));
	if (b) {
		b->slot = slot;
		b->incomplete = 1;
		unsigned int give = var_give ? var_give : size;

		b->size = var_split0 && var_split0 < give ? var_split0 : give;
		b->size2 = give - b->size;
		b->pa2 = b->size2 ? b->pa - 0x8000u : 0;	/* the slot's start */
	}
	return b;
}

int ms_get_varbuf_size(void *h, unsigned int index)
{
	struct fbuf *b = h;

	return index ? (int)b->size2 : (int)b->size;
}

unsigned int ms_get_buf_pa_idx(void *h, unsigned int index)
{
	struct fbuf *b = h;

	return index == 1 ? b->pa2 : b->pa;
}

unsigned long ms_get_buf_va_idx(void *h, unsigned int index)
{
	unsigned int pa = ms_get_buf_pa_idx(h, index);

	return pa ? pa | 0x80000000u : 0;
}

int ms_buf_free(void *buf, enum MS_TAG tag)
{
	struct fbuf *b = buf;

	if (!b || !b->used || !(b->tags & tag)) {
		ms_free_errors++;
		return -1;
	}
	if (tag != MS_GS && b->refs > 0)
		b->refs--;
	if (tag == MS_GS || !b->refs)
		b->tags &= ~tag;
	if (!b->tags) {
		b->used = 0;
		b->incomplete = 0;	/* ms completes a freed incomplete buffer */
	}
	return 0;
}

int ms_reserve_buffer(void *buf, enum MS_TAG caller, unsigned int ddr, unsigned int fd)
{
	unsigned int pa = (unsigned int)(unsigned long)buf;
	int p, i;

	(void)ddr; (void)fd;
	for (p = 0; p < NPOOL; p++)
		for (i = 0; i < NBUF; i++)
			if (fp[p].used && fp[p].buf[i].used && fp[p].buf[i].pa == pa) {
				fp[p].buf[i].tags |= caller;
				fp[p].buf[i].refs++;
				return 0;
			}
	return -1;
}

unsigned int ms_get_buf_pa(void *h)
{
	return ((struct fbuf *)h)->pa;
}

unsigned long ms_get_buf_va(void *h)
{
	return ((struct fbuf *)h)->pa | 0x80000000u;
}

unsigned int ms_get_ddr_id(void *h)
{
	(void)h;
	return 0;
}

int ms_fixed_pool_layout_change(ms_hybrid_pool_info_t arr[], int n, int ver)
{
	int i;

	layout_call_pools = n;
	for (i = 0; i < n; i++) {
		struct fpool *f = fpool_of(arr[i].layout_pool);
		ms_fixed_pool_layout_t *l = arr[i].layout_attr;

		if (!f)
			return -1;
		f->layout_calls++;
		f->layout_n = n;
		f->layout_ver = ver;
		f->layout_size0 = l->fbds[0].size;
		f->layout_nr0 = l->fbds[0].nr;
	}
	return 0;
}

int ms_varlen_pool_layout_change(ms_pool_t *pool, const ms_varlen_pool_layout_t *l, int ver)
{
	struct fpool *f = fpool_of(pool);

	if (!f)
		return -1;
	f->layout_calls++;
	f->layout_ver = ver;
	f->layout_size0 = l->vbds[0].size;
	f->layout_nr0 = l->vbds[0].slot_id;
	return 0;
}

void ms_notify_fromGs(ms_pool_t *pool, int ver)
{
	struct fpool *f = fpool_of(pool);

	if (f)
		f->notified_ver = ver;
}

int ms_get_fixed_pool_usage_in_order(ms_pool_t *pool, int *count, fragment_t *frag)
{
	struct fpool *f = fpool_of(pool);
	int i, n = 0;

	if (!f)
		return -1;
	for (i = 0; i < f->nbuf && n < *count; i++)
		if (f->buf[i].used) {
			frag[n].is_used = 1;
			frag[n].start_pa = f->buf[i].pa;
			n++;
		}
	*count = n;
	return 0;
}

int ms_varlen_buf_complete(ms_pool_t *pool, unsigned int slot, void *buf, unsigned int used)
{
	struct fpool *f = fpool_of(pool);

	struct fbuf *b = buf;

	(void)used;
	if (!f || !b || !b->used || b->slot != slot)
		return -1;
	b->incomplete = 0;
	f->completes++;
	return 0;
}

int ms_varlen_get_usedbuf_counter(ms_pool_t *pool, unsigned int slot)
{
	struct fpool *f = fpool_of(pool);
	int i, n = 0;

	if (!f)
		return -1;
	for (i = 0; i < f->nbuf; i++)
		n += f->buf[i].used && f->buf[i].slot == slot;
	return n;
}

/* the AHB form gs uses; sz is a target address, not dereferenced on the host */
int ms_varlen_buf_complete_sz(ms_pool_t *pool, unsigned int slot, void *buf,
			      const unsigned int sz[2])
{
	(void)sz;
	return ms_varlen_buf_complete(pool, slot, buf, 0);
}

void *ms_phy_address(void *va)
{
	return va;
}

static int bufs_used(int pool)
{
	int i, n = 0;

	for (i = 0; i < NBUF; i++)
		n += fp[pool].buf[i].used;
	return n;
}

/* ---- graph notifications ---- */

static int notes, note_status, note_id;
static void *note_priv;

static int on_notify(int status, int graph_ver_id, void *priv)
{
	notes++;
	note_status = status;
	note_id = graph_ver_id;
	note_priv = priv;
	return 0;
}

/* ---- helpers ---- */

static struct video_bufinfo_t tmpl;
static int priv_cookie;

static BUFFER_POOL_HDL make_pool(const char *name, int type, int *ms_index)
{
	mspool_info_t m;

	memset(&m, 0, sizeof(m));
	m.name = (char *)name;
	m.size = 0x100000;
	m.type = type;
	CHECK_EQ(gs_create_hybrid_buffer_pool(&m, 1, 0), GS_OK);
	if (ms_index)
		*ms_index = (int)((long)((struct gs_pool *)m.pool)->ms_pool - 1);
	return m.pool;
}

static void init_tmpl(void)
{
	memset(&tmpl, 0, sizeof(tmpl));
	tmpl.count = 1;
	tmpl.buf[0].mtype = TYPE_FIX_MEM;
	tmpl.buf[0].size = 0x1000;
	tmpl.buf[0].width = 64;
	tmpl.buf[0].height = 32;
}

static void reset_world(void)
{
	gs_core_exit();
	CHECK_EQ(live_allocs, 0);
	gs_core_init();
	memset(fp, 0, sizeof(fp));
	nputq = nstops = nclocks = 0;
	putjob_calls = putjob_fail_next = 0;
	notes = 0;
	clock_ret = -1;
	ms_free_errors = 0;
	var_give = var_split0 = 0;
	var_probes = var_refused = 0;
	keep_on = copy_ret = 0;
	keep_refresh = 0;
	ncopyq = 0;
}

/* apply version id alone */
static int apply_one(int id)
{
	APPLY_LIST_HDL a = gs_create_apply_list();
	int r;

	CHECK(a != NULL);
	CHECK_EQ(gs_add_graph_to_apply_list(a, id), GS_OK);
	r = gs_apply(a);
	CHECK_EQ(gs_destroy_apply_list(a), GS_OK);
	gs_deliver_notifications();
	return r;
}

/* ---- tests ---- */

static void test_build(void)
{
	BUFFER_POOL_HDL pools[4] = { 0 }, ret_b = NULL;
	GRAPH_HDL g, gr;
	int id, vno, n;
	ENTITY_FD fds[4];

	reset_world();
	pools[0] = make_pool("p0", POOL_FIXED_SIZE, NULL);
	g = gs_create_graph(on_notify, &priv_cookie, "g0");
	CHECK(g != NULL);
	CHECK_EQ(gs_new_graph_version(g, 0), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_new_graph_version(NULL, 1), GS_INVALID_ARGUMENT);
	id = gs_new_graph_version(g, 1);
	CHECK(id > 0);
	CHECK_EQ(gs_get_ver_id(g, 1), id);
	CHECK_EQ(gs_get_ver_id(g, 7), -1);
	CHECK(gs_get_ver_id(g, 0) > 0);			/* the default version */
	CHECK_EQ(gs_get_graph_ver_no(id, &gr, &vno), GS_OK);
	CHECK(gr == g);
	CHECK_EQ(vno, 1);
	CHECK_EQ(gs_get_graph_ver_no(9999, &gr, &vno), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_change_graph_name(g, "renamed"), GS_OK);

	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, BAD_FD, pools, &tmpl, "b", NULL), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC_FD, pools, &tmpl, NULL, NULL), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_add_link(id + 100, CAP_FD, ENC_FD, pools, &tmpl, "b", NULL), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC_FD, pools, &tmpl, "cap0", &ret_b), GS_OK);
	CHECK(ret_b != NULL);
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC_FD, pools, &tmpl, "cap0", NULL), GS_DUPLICATED_LINK);
	/* capture already writes cap0: another output name conflicts */
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC2_FD, pools, &tmpl, "other", NULL), GS_LINK_CONFLICT);
	/* a second reader of cap0 is fine */
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC2_FD, pools, &tmpl, "cap0", NULL), GS_OK);
	CHECK_EQ(gs_ver_by_id(id)->nenode, 3);
	CHECK_EQ(gs_find_bnode(gs_ver_by_id(id), "cap0")->ndst, 2);

	/* not applied yet: queries see nothing */
	CHECK_EQ(gs_query_entity_fd(CAP_FD, DOWN_STREAM, fds, 4), 0);
	CHECK_EQ(apply_one(id), GS_OK);
	n = gs_query_entity_fd(CAP_FD, DOWN_STREAM, fds, 4);
	CHECK_EQ(n, 2);
	CHECK(fds[0] == ENC_FD && fds[1] == ENC2_FD);
	CHECK_EQ(gs_query_entity_fd(ENC_FD, UPPER_STREAM, fds, 4), 1);
	CHECK(fds[0] == CAP_FD);
	CHECK_EQ(gs_query_entity_fd(CAP_FD, DOWN_STREAM, fds, 1), GS_PARTIAL_FDS);
	CHECK_EQ(gs_query_entity_fd(0, UPPER_STREAM, fds, 4), 1);	/* the heads */
	CHECK_EQ(gs_query_entity_fd(0, DOWN_STREAM, fds, 4), 2);	/* the tails */
	/* the running version cannot be changed or deleted */
	CHECK_EQ(gs_add_link(id, VPE_FD, DISP_FD, pools, &tmpl, "x", NULL), GS_WRONG_GRAPH);
	CHECK_EQ(gs_del_graph_version(id), GS_WRONG_GRAPH);
	CHECK_EQ(gs_destroy_graph(g), GS_OLD_VERSION_NOT_FINISH);
	CHECK_EQ(gs_destroy_buffer_pool(pools[0]), GS_RESOURCE_LEAK);
	complete_all();
}

static void test_layouts(void)
{
	mspool_info_t m[2];
	POOL_LAYOUT_HDL l0, l1, lv;
	BUFFER_POOL_HDL pv, pools[4] = { 0 };
	GRAPH_HDL g;
	int ia, ib, iv, id;

	reset_world();
	memset(m, 0, sizeof(m));
	m[0].name = "hyA";
	m[0].size = 0x200000;
	m[1].name = "hyB";
	m[1].size = 0x100000;
	CHECK_EQ(gs_create_hybrid_buffer_pool(m, 2, 0x8000000), GS_OK);
	CHECK(m[0].pool && m[1].pool);
	CHECK(((struct gs_pool *)m[1].pool)->agent == m[0].pool);
	ia = (int)((long)((struct gs_pool *)m[0].pool)->ms_pool - 1);
	ib = (int)((long)((struct gs_pool *)m[1].pool)->ms_pool - 1);
	pv = make_pool("var", POOL_VAR_SIZE, &iv);

	m[0].ddr_vch = 9;
	CHECK_EQ(gs_create_hybrid_buffer_pool(m, 1, 0), GS_INVALID_ARGUMENT);
	m[0].ddr_vch = 0;
	ms_create_fail = 1;
	CHECK_EQ(gs_create_hybrid_buffer_pool(m, 1, 0), GS_INTERNAL_ERROR);
	ms_create_fail = 0;

	l0 = gs_new_pool_layout(m[0].pool);
	l1 = gs_new_pool_layout(m[1].pool);
	lv = gs_new_pool_layout(pv);
	CHECK(l0 && l1 && lv);
	CHECK_EQ(gs_change_fix_pool_layout_count(l0, 0x1000, 4, 0, 2), GS_OK);
	CHECK_EQ(gs_change_fix_pool_layout_count(l0, 0x1000, 4, 0, 2), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_change_fix_pool_layout_count(l0, 0x1000, 4, 96, 2), GS_OUT_OF_RANGE);
	CHECK_EQ(gs_change_fix_pool_layout_count(l0, 0, 4, 1, 2), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_change_fix_pool_layout_count(l1, 0x800, 2, 0, 2), GS_OK);
	CHECK_EQ(gs_change_var_pool_layout_count(l1, 0x800, 0x100, ENC_FD, 1, 2), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_change_var_pool_layout_count(lv, 0x8000, 0x2000, ENC_FD, 0, 0), GS_OK);
	CHECK_EQ(gs_set_ms_extra_layout(m[0].pool, m[1].pool, 0x100, 1), GS_OK);
	CHECK_EQ(gs_set_ms_extra_layout(m[0].pool, NULL, 0x100, 1), GS_INVALID_ARGUMENT);

	g = gs_create_graph(on_notify, NULL, "lay");
	id = gs_new_graph_version(g, 3);
	init_tmpl();
	pools[0] = m[0].pool;
	CHECK_EQ(gs_add_link(id, CAP_FD, VPE_FD, pools, &tmpl, "c", NULL), GS_OK);
	pools[0] = m[1].pool;
	CHECK_EQ(gs_add_link(id, VPE_FD, ENC_FD, pools, &tmpl, "v", NULL), GS_OK);
	pools[0] = pv;
	CHECK_EQ(gs_add_link(id, ENC_FD, DISP_FD, pools, &tmpl, "bs", NULL), GS_OK);
	CHECK_EQ(apply_one(id), GS_OK);
	/* the two hybrid members change in one call, with the version number */
	CHECK_EQ(fp[ia].layout_calls, 1);
	CHECK_EQ(fp[ib].layout_calls, 1);
	CHECK_EQ(fp[ia].layout_n, 2);
	CHECK_EQ(fp[ia].layout_ver, 3);
	CHECK_EQ(fp[ia].layout_size0, 0x1000);
	CHECK_EQ(fp[ia].layout_nr0, 4);
	CHECK_EQ(fp[ib].layout_nr0, 2);
	CHECK_EQ(fp[iv].layout_calls, 1);
	CHECK_EQ(fp[iv].layout_size0, 0x8000);
	CHECK_EQ(fp[iv].layout_nr0, ENC_FD);
	/* unchanged layouts are not handed again */
	CHECK_EQ(gs_reset_pool_layout(l1), GS_OK);
	CHECK(((struct gs_pool *)m[1].pool)->layout_modified);
	CHECK_EQ(gs_del_pool_layout(l1), GS_OK);
	CHECK_EQ(gs_del_pool_layout(l1), GS_INVALID_ARGUMENT);
	CHECK_EQ(sch_change_pool_layout((void **)&m[0].pool, 1, 5), 0);
	CHECK_EQ(fp[ia].layout_calls, 2);
	CHECK_EQ(fp[ia].layout_ver, 5);
	complete_all();
}

/* capture -> h26x over one fixed pool: the minimal graph of the README */
static int build_cap_enc(GRAPH_HDL *pg, int *pms, int ver_no)
{
	BUFFER_POOL_HDL pools[4] = { 0 };
	GRAPH_HDL g;
	int id;

	pools[0] = make_pool("cap_pool", POOL_FIXED_SIZE, pms);
	g = gs_create_graph(on_notify, &priv_cookie, "ce");
	id = gs_new_graph_version(g, ver_no);
	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC_FD, pools, &tmpl, "cap0", NULL), GS_OK);
	*pg = g;
	return id;
}

static void test_flow(void)
{
	struct video_entity_job_t *c, *e;
	unsigned int pa;
	GRAPH_HDL g;
	int ms, id, i;

	reset_world();
	id = build_cap_enc(&g, &ms, 1);
	notes = 0;
	CHECK_EQ(apply_one(id), GS_OK);
	/* the empty version 0 is reported idle as (0, 0, NULL) */
	CHECK_EQ(notes, 1);
	CHECK_EQ(note_status, GRAPH_VER_IDLE);
	CHECK_EQ(note_id, 0);
	CHECK(note_priv == NULL);
	/* capture gets GS_DEF_BUF_COUNT jobs, each with an output buffer */
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT);
	CHECK_EQ(bufs_used(ms), GS_DEF_BUF_COUNT);
	c = find_job(CAP_FD);
	CHECK_EQ(c->ver, 1);
	CHECK(c->src_callback == gs_job_callback);
	CHECK_EQ(c->out_buf.count, 1);
	CHECK_EQ(c->out_buf.buf[0].size, 0x1000);
	CHECK_EQ(c->out_buf.buf[0].width, 64);
	CHECK(c->out_buf.buf[0].addr_pa != 0);
	CHECK_EQ(c->out_buf.buf[0].buf_prop.max_p_num, GS_PROPS);
	CHECK(c->in_prop.p != NULL && c->in_prop.max_p_num == GS_PROPS);
	pa = c->out_buf.buf[0].addr_pa;
	/* the capture writes a property for downstream */
	((struct video_property_t *)c->out_buf.buf[0].buf_prop.p)[0].id = ID_DST_DIM;
	((struct video_property_t *)c->out_buf.buf[0].buf_prop.p)[0].value = (64 << 16) | 32;
	complete(c, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	CHECK(e != NULL);
	CHECK_EQ(e->in_buf.buf[0].addr_pa, pa);
	CHECK_EQ(((struct video_property_t *)e->in_buf.buf[0].buf_prop.p)[0].id, ID_DST_DIM);
	/* the capture's buffer stays with the encoder: no new capture job yet */
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT - 1);
	{
		unsigned int left = 9, done = 9, head = 9;

		CHECK_EQ(sch_get_left_frames_by_entity(ENC_FD, &left), 0);
		CHECK_EQ(left, GS_DEF_BUF_COUNT - 1);	/* three being captured */
		CHECK_EQ(sch_get_done_frames_by_entity(CAP_FD, 0, &done), 0);
		CHECK_EQ(done, GS_DEF_BUF_COUNT - 1);
		CHECK_EQ(sch_get_head_buf_cnt_by_entity(ENC_FD, &head), 0);
		CHECK_EQ(head, GS_DEF_BUF_COUNT);
		CHECK_EQ(sch_get_left_frames_by_entity(CAP_FD, &left), -2);
		CHECK_EQ(sch_get_left_frames_by_entity(BAD_FD, &left), -1);
	}
	CHECK_EQ(sch_check_job_schduler(ENC_FD), 0);
	now_ms += 5000;
	CHECK_EQ(sch_check_job_schduler(CAP_FD), -1);	/* stuck for 5 s */
	complete(e, JOB_STATUS_FINISH);
	/* the frame went through: freed, and capture gets a job again */
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT);
	CHECK_EQ(bufs_used(ms), GS_DEF_BUF_COUNT);
	/* a failed capture: its buffer goes back, nothing for the encoder */
	complete_fd(CAP_FD, JOB_STATUS_FAIL);
	CHECK_EQ(count_jobs(ENC_FD), 0);
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT);
	CHECK_EQ(gs_find_running_enode(CAP_FD)->cnt.cb_fail, 1);
	/* many frames: every one reaches the encoder */
	for (i = 0; i < 20; i++) {
		complete_fd(CAP_FD, JOB_STATUS_FINISH);
		complete_fd(ENC_FD, JOB_STATUS_FINISH);
	}
	CHECK_EQ(gs_find_running_enode(ENC_FD)->cnt.cb_succ, 21);
	CHECK_EQ(ms_free_errors, 0);
	complete_all();
	CHECK_EQ(lock_errors, 0);
}

static void test_ratio_count(void)
{
	GRAPH_HDL g;
	int ms, id, i;

	reset_world();
	id = build_cap_enc(&g, &ms, 1);
	CHECK_EQ(gs_set_flow_ratio(id, ENC_FD, METHOD_BY_RATIO, 30, 15), GS_OK);
	CHECK_EQ(gs_set_flow_ratio(id, ENC_FD, METHOD_BY_RATIO, 0, 15), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_set_flow_ratio(id, ENC_FD, 2, 1, 1), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_set_flow_ratio(id, ENC2_FD, METHOD_BY_RATIO, 1, 1), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_set_flow_ratio(id, ENC_FD, METHOD_BY_TIMESTAMP, 0, 0), GS_OK);
	CHECK(gs_find_enode(gs_ver_by_id(id), CAP_FD)->flags & EN_TIMESTAMP_FILLER);
	CHECK_EQ(gs_set_buffer_count(id, "cap0", 2, MAX_BUF_COUNT), GS_OK);
	CHECK_EQ(gs_set_buffer_count(id, NULL, 2, MAX_BUF_COUNT), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_set_buffer_count(id, "cap0", -1, MAX_BUF_COUNT), GS_INVALID_ARGUMENT);
	CHECK_EQ(apply_one(id), GS_OK);
	CHECK_EQ(count_jobs(CAP_FD), 2);
	/* 30:15: every other frame */
	for (i = 0; i < 10; i++) {
		complete_fd(CAP_FD, JOB_STATUS_FINISH);
		complete_fd(ENC_FD, JOB_STATUS_FINISH);
	}
	CHECK_EQ(gs_find_running_enode(ENC_FD)->cnt.putjob, 5);
	CHECK_EQ(gs_find_running_enode(ENC_FD)->cnt.skip, 5);
	complete_all();
}

/*
 * A job coming back schedules its own graph only (the NBD Apps' audio
 * graphs call back ~170 times a second; their video graph need not be
 * walked for each); an apply and the service take them all.
 */
static void test_graph_scope(void)
{
	BUFFER_POOL_HDL pools[4] = { 0 };
	struct gs_graph *ga, *gb;
	GRAPH_HDL g, g2;
	unsigned int runs;
	int ms, id, id2;

	reset_world();
	id = build_cap_enc(&g, &ms, 1);
	pools[0] = make_pool("p2", POOL_FIXED_SIZE, NULL);
	g2 = gs_create_graph(on_notify, NULL, "other");
	id2 = gs_new_graph_version(g2, 1);
	CHECK_EQ(gs_add_link(id2, CAP2_FD, VPE2_FD, pools, &tmpl, "c2", NULL), GS_OK);
	CHECK_EQ(apply_one(id), GS_OK);
	CHECK_EQ(apply_one(id2), GS_OK);
	ga = g;
	gb = g2;
	runs = gb->runs;
	CHECK(runs > 0);
	CHECK_EQ(complete_fd(CAP_FD, JOB_STATUS_FINISH), 0);
	CHECK_EQ(count_jobs(ENC_FD), 1);		/* its own graph ran */
	CHECK_EQ(gb->runs, runs);			/* the other did not */
	CHECK(ga->runs > 0);
	CHECK_EQ(complete_fd(CAP2_FD, JOB_STATUS_FINISH), 0);
	CHECK(gb->runs > runs);
	CHECK_EQ(count_jobs(VPE2_FD), 1);
	runs = gb->runs;
	gs_service();
	CHECK(gb->runs > runs);
	complete_all();
}

static void test_exhaust(void)
{
	GRAPH_HDL g;
	int ms, id;

	reset_world();
	id = build_cap_enc(&g, &ms, 1);
	CHECK_EQ(gs_set_buffer_count(id, "cap0", 10, MAX_BUF_COUNT), GS_OK);
	fp[ms].nbuf = 3;
	service_requests = 0;
	CHECK_EQ(apply_one(id), GS_OK);
	CHECK_EQ(count_jobs(CAP_FD), 3);
	CHECK(gs_find_running_enode(CAP_FD)->blocked);
	CHECK(service_requests > 0);			/* retried by the service timer */
	CHECK(gs_find_running_enode(CAP_FD)->cnt.nobuf > 0);
	/* the encoder is not given input while it waits for... nothing: no output node */
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(ENC_FD), 1);
	CHECK_EQ(count_jobs(CAP_FD), 2);
	complete_fd(ENC_FD, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(CAP_FD), 3);
	complete_all();
}

static void test_reserve(void)
{
	struct video_entity_job_t *e;
	struct video_bufinfo_t bi;
	GRAPH_HDL g;
	int ms, id;
	unsigned int pa, tag = MS_EM << 3;

	reset_world();
	id = build_cap_enc(&g, &ms, 1);
	CHECK_EQ(apply_one(id), GS_OK);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	pa = e->in_buf.buf[0].addr_pa;
	/* the encoder keeps its input past the job (video_reserve_buffer) */
	CHECK_EQ(gs_buf_reserve(e, 0, 0, tag), 0);
	CHECK_EQ(gs_buf_reserve((void *)&bi, 0, 0, tag), -1);	/* not a gs job */
	complete(e, JOB_STATUS_FINISH);
	/* gs dropped its reference; the buffer stays for the reservation */
	CHECK_EQ(bufs_used(ms), GS_DEF_BUF_COUNT + 1);
	/* em frees with what its handle keeps: pa and ddr only */
	memset(&bi, 0, sizeof(bi));
	bi.count = 1;
	bi.buf[0].addr_pa = pa;
	CHECK_EQ(gs_buf_free(&bi, 0, tag), 0);
	CHECK_EQ(bufs_used(ms), GS_DEF_BUF_COUNT);
	CHECK_EQ(gs_buf_free(&bi, 0, tag), -1);		/* not reserved any more */
	CHECK_EQ(ms_free_errors, 0);
	CHECK_EQ(gs_buf_alloc(e, 1, &bi), -1);
	CHECK_EQ(gs_buf_complete(&bi, 100), -1);		/* no such buffer any more */
	CHECK_EQ(gs_buf_complete(&bi, 0), -1);
	CHECK(gs_va_to_pa((void *)0x1234) == (void *)0x1234);
	complete_all();
}

/*
 * encoder -> [bs] (variable-size pool) -> display, the AHB DVR's encoder
 * path: the encoder's queued job holds no buffer (gs only probed ms), its
 * preprocess (buffer_realloc_func) gets the real one, a second realloc
 * keeps it, completion hands it on.
 */
static void test_varlen(void)
{
	BUFFER_POOL_HDL pf[4] = { 0 }, pv[4] = { 0 };
	struct video_entity_job_t *e;
	unsigned int pa, cnt = 9;
	GRAPH_HDL g;
	int msf, msv, id;

	reset_world();
	pf[0] = make_pool("yuv", POOL_FIXED_SIZE, &msf);
	pv[0] = make_pool("bs", POOL_VAR_SIZE, &msv);
	g = gs_create_graph(on_notify, NULL, "var");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC_FD, pf, &tmpl, "c", NULL), GS_OK);
	tmpl.buf[0].mtype = TYPE_VARI_MEM;
	tmpl.buf[0].vari_win_size = 0x4000;
	CHECK_EQ(gs_add_link(id, ENC_FD, DISP_FD, pv, &tmpl, "bs", NULL), GS_OK);
	CHECK_EQ(apply_one(id), GS_OK);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	CHECK(e != NULL);
	/* queued: probed, nothing held */
	CHECK_EQ(var_probes, 1);
	CHECK_EQ(bufs_used(msv), 0);
	CHECK_EQ(e->out_buf.buf[0].addr_pa, 0);
	CHECK_EQ(e->out_buf.buf[0].addr_va, 0);
	CHECK_EQ(e->out_buf.buf[0].need_realloc_val, 1);
	CHECK_EQ(e->out_buf.buf[0].size, 0x4000);	/* the window */
	CHECK_EQ(sch_get_var_allocate_count_by_entity(ENC_FD, &cnt), 0);
	CHECK_EQ(cnt, 0);
	/* em's h26x preprocess */
	CHECK_EQ(gs_buf_realloc(&e->out_buf, (int)e->id), 0);
	pa = e->out_buf.buf[0].addr_pa;
	CHECK(pa != 0);
	CHECK_EQ(e->out_buf.buf[0].addr_va, pa | 0x80000000u);
	CHECK_EQ(e->out_buf.buf[0].buf_header_addr != 0, 1);
	CHECK_EQ(bufs_used(msv), 1);
	CHECK_EQ(sch_get_var_allocate_count_by_entity(ENC_FD, &cnt), 0);
	CHECK_EQ(cnt, 1);
	/* the run buffer has its buffer: kept, not a second one in the slot */
	CHECK_EQ(gs_buf_realloc(&e->out_buf, (int)e->id), 0);
	CHECK_EQ(e->out_buf.buf[0].addr_pa, pa);
	CHECK_EQ(bufs_used(msv), 1);
	CHECK_EQ(var_refused, 0);
	CHECK_EQ(gs_buf_complete(&e->out_buf, 0x100), 0);
	CHECK_EQ(fp[msv].completes, 1);
	CHECK_EQ(gs_buf_realloc(&e->in_buf, 1), -1);	/* a fixed-size buffer */
	complete(e, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(DISP_FD), 1);
	CHECK_EQ(find_job(DISP_FD)->in_buf.buf[0].addr_pa, pa);
	/* the next frame, the display still holding the first */
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	CHECK(e != NULL);
	CHECK_EQ(e->out_buf.buf[0].addr_pa, 0);
	CHECK_EQ(gs_buf_realloc(&e->out_buf, (int)e->id), 0);
	CHECK(e->out_buf.buf[0].addr_pa != 0 && e->out_buf.buf[0].addr_pa != pa);
	CHECK_EQ(bufs_used(msv), 2);
	CHECK_EQ(gs_buf_complete(&e->out_buf, 0x100), 0);
	complete(e, JOB_STATUS_FINISH);
	complete_all();
	CHECK_EQ(ms_free_errors, 0);
	CHECK_EQ(var_refused, 0);
}

/*
 * ms handed out less than asked (the encoder output pool's half-size retry)
 * or a buffer in two fragments (a ring pool's wrap): the job's buf[0] has
 * the first fragment's real size and buf[1] the rest, so the encoder stops
 * at the end of the buffer and vpd copies only what is mapped (cb2: a
 * 92 KiB picture in an 80 KiB buffer, copied past the pool's mapping).
 */
static void test_varlen_fragments(void)
{
	BUFFER_POOL_HDL pf[4] = { 0 }, pv[4] = { 0 };
	struct video_entity_job_t *e;
	GRAPH_HDL g;
	int msf, msv, id;

	reset_world();
	pf[0] = make_pool("yuv", POOL_FIXED_SIZE, &msf);
	pv[0] = make_pool("bs", POOL_VAR_SIZE, &msv);
	g = gs_create_graph(on_notify, NULL, "var");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC_FD, pf, &tmpl, "c", NULL), GS_OK);
	tmpl.buf[0].mtype = TYPE_VARI_MEM;
	tmpl.buf[0].size = 0x40000;
	tmpl.buf[0].vari_win_size = 0x28000;
	CHECK_EQ(gs_add_link(id, ENC_FD, DISP_FD, pv, &tmpl, "bs", NULL), GS_OK);
	CHECK_EQ(apply_one(id), GS_OK);

	/* half of the window */
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	CHECK(e != NULL);
	CHECK_EQ(e->out_buf.buf[0].size, 0x28000);	/* asked: the window */
	var_give = 0x14000;
	CHECK_EQ(gs_buf_realloc(&e->out_buf, (int)e->id), 0);
	CHECK_EQ(e->out_buf.buf[0].size, 0x14000);
	CHECK_EQ(e->out_buf.buf[1].size, 0);
	CHECK_EQ(e->out_buf.buf[1].addr_pa, 0);
	CHECK_EQ(gs_buf_complete(&e->out_buf, 0x100), 0);
	complete(e, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);

	/* the window again, wrapped at the end of the slot */
	var_give = 0;
	var_split0 = 0x6000;
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	CHECK(e != NULL);
	CHECK_EQ(gs_buf_realloc(&e->out_buf, (int)e->id), 0);
	CHECK_EQ(e->out_buf.buf[0].size, 0x6000);
	CHECK_EQ(e->out_buf.buf[1].size, 0x28000 - 0x6000);
	CHECK_EQ(e->out_buf.buf[1].addr_pa, e->out_buf.buf[0].addr_pa - 0x8000u);
	CHECK_EQ(e->out_buf.buf[1].addr_va, e->out_buf.buf[1].addr_pa | 0x80000000u);
	CHECK_EQ(gs_buf_complete(&e->out_buf, 0x100), 0);
	complete(e, JOB_STATUS_FINISH);
	CHECK_EQ(find_job(DISP_FD)->in_buf.buf[1].size, 0x28000 - 0x6000);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);

	/* and one in one piece has no second fragment */
	var_split0 = 0;
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	CHECK(e != NULL);
	CHECK_EQ(gs_buf_realloc(&e->out_buf, (int)e->id), 0);
	CHECK_EQ(e->out_buf.buf[0].size, 0x28000);
	CHECK_EQ(e->out_buf.buf[1].size, 0);
	CHECK_EQ(e->out_buf.buf[1].addr_pa, 0);
	CHECK_EQ(gs_buf_complete(&e->out_buf, 0x100), 0);
	complete(e, JOB_STATUS_FINISH);
	CHECK_EQ(find_job(DISP_FD)->in_buf.buf[0].size, 0x28000);
	complete_all();
	CHECK_EQ(ms_free_errors, 0);
}

/*
 * datain -> [disp_dec_in] (variable-size pool) -> decoder, the NBD NVR's
 * playback path: the datain head gets its count of jobs at once (7 here),
 * all waiting for VPD_PUT_COPY_MULTI_DIN with no memory; one slot (the
 * datain fd) has room for two windows, ms one incomplete buffer in it.
 * Each job gets its buffer when vpd starts it (datain preprocess), the
 * decoder keeps the finished ones. With a real buffer per queued job,
 * one job had the slot's buffer and the job vpd started got none
 * ("buffer_realloc_func (job N) failed", the playback stopped).
 */
#define DIN_FD		EM_FD(TYPE_DATAIN, 0, 0, 8)
#define DEC_FD		EM_FD(TYPE_DECODER, 0, 0, 8)

/* what vpd does with a datain job: preprocess, copy, postprocess, callback */
static unsigned int din_push(struct video_entity_job_t *j, int status)
{
	unsigned int pa;

	CHECK_EQ(j->out_buf.buf[0].need_realloc_val, 1);
	CHECK_EQ(gs_buf_realloc(&j->out_buf, (int)j->id), 0);
	pa = j->out_buf.buf[0].addr_pa;
	CHECK(pa != 0);
	if (status == JOB_STATUS_FINISH)
		CHECK_EQ(gs_buf_complete(&j->out_buf, 0x200), 0);
	complete(j, status);
	return pa;
}

static void test_datain(void)
{
	BUFFER_POOL_HDL pv[4] = { 0 };
	struct video_entity_job_t *j, *d;
	unsigned int pa1, pa2, cnt = 9;
	GRAPH_HDL g;
	int msv, id, i;

	reset_world();
	pv[0] = make_pool("disp_dec_in_ddr0", POOL_VAR_SIZE, &msv);
	g = gs_create_graph(on_notify, NULL, "din");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	tmpl.buf[0].mtype = TYPE_VARI_MEM;
	tmpl.buf[0].size = 1059496;
	tmpl.buf[0].vari_win_size = 442368;
	CHECK_EQ(gs_add_link(id, DIN_FD, DEC_FD, pv, &tmpl, "din0", NULL), GS_OK);
	CHECK_EQ(gs_set_buffer_count(id, "din0", 7, MAX_BUF_COUNT), GS_OK);
	CHECK_EQ(apply_one(id), GS_OK);
	/* all seven queued, none holding memory */
	CHECK_EQ(count_jobs(DIN_FD), 7);
	CHECK_EQ(var_probes, 7);
	CHECK_EQ(bufs_used(msv), 0);
	CHECK_EQ(gs.alloc_fail, 0);
	for (i = 0; i < nputq; i++) {
		CHECK_EQ(putq[i]->out_buf.buf[0].addr_pa, 0);
		CHECK_EQ(putq[i]->out_buf.buf[0].size, 442368);
	}
	CHECK_EQ(sch_get_var_allocate_count_by_entity(DIN_FD, &cnt), 0);
	CHECK_EQ(cnt, 0);

	/* vpd puts a bitstream: the job started gets the slot's buffer */
	pa1 = din_push(find_job(DIN_FD), JOB_STATUS_FINISH);
	CHECK_EQ(bufs_used(msv), 1);
	d = find_job(DEC_FD);
	CHECK(d != NULL);
	CHECK_EQ(d->in_buf.buf[0].addr_pa, pa1);
	/* the next one while the decoder holds the first */
	pa2 = din_push(find_job(DIN_FD), JOB_STATUS_FINISH);
	CHECK(pa2 != pa1);
	CHECK_EQ(bufs_used(msv), 2);
	CHECK_EQ(sch_get_var_allocate_count_by_entity(DIN_FD, &cnt), 0);
	CHECK_EQ(cnt, 2);
	/* the frames the decoder holds count against the node's 7 */
	CHECK_EQ(count_jobs(DIN_FD), 5);
	CHECK_EQ(count_jobs(DEC_FD), 2);

	/* a started job that fails gives its incomplete buffer back */
	din_push(find_job(DIN_FD), JOB_STATUS_FAIL);
	CHECK_EQ(bufs_used(msv), 2);
	/* one incomplete buffer per slot: a second started job waits for it */
	j = find_job(DIN_FD);
	CHECK_EQ(gs_buf_realloc(&j->out_buf, (int)j->id), 0);
	for (i = 0; i < nputq; i++)
		if (putq[i] != j && (ENTITY_FD)putq[i]->fd == DIN_FD)
			break;
	CHECK(i < nputq);
	CHECK_EQ(gs_buf_realloc(&putq[i]->out_buf, (int)putq[i]->id), -1);
	CHECK_EQ(putq[i]->out_buf.buf[0].addr_pa, 0);
	CHECK_EQ(gs_buf_complete(&j->out_buf, 0x200), 0);
	complete(j, JOB_STATUS_FINISH);
	CHECK_EQ(bufs_used(msv), 3);

	/* the decoder done: its buffers go back */
	while (complete_fd(DEC_FD, JOB_STATUS_FINISH) == 0)
		;
	CHECK_EQ(bufs_used(msv), 0);
	complete_all();
	CHECK_EQ(ms_free_errors, 0);
}

static void test_switch(void)
{
	BUFFER_POOL_HDL pools[4] = { 0 };
	struct video_entity_job_t *e;
	unsigned int pa, en = 1;
	GRAPH_HDL g;
	int ms, id1, id2, id3, i;

	reset_world();
	id1 = build_cap_enc(&g, &ms, 1);
	CHECK_EQ(apply_one(id1), GS_OK);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	pa = e->in_buf.buf[0].addr_pa;
	CHECK_EQ(sch_set_reserve_tag(pa, 1), 0);
	CHECK_EQ(sch_set_reserve_tag(pa, 1), 1);
	CHECK_EQ(sch_set_reserve_tag(0x1, 1), 0xffffffff);
	CHECK_EQ(sch_find_buffer_by_fd(CAP_FD, GS_SCH_OUT, 0, NULL, NULL, NULL), pa);

	/* version 2: capture -> encoder 2; the first encoder leaves */
	pools[0] = gs_find_bnode(gs_ver_by_id(id1), "cap0")->pool[0];
	id2 = gs_new_graph_version(g, 2);
	init_tmpl();
	CHECK_EQ(gs_add_link(id2, CAP_FD, ENC2_FD, pools, &tmpl, "cap0", NULL), GS_OK);
	CHECK_EQ(sch_set_no_call_em_stop(CAP_FD, &en), 0);
	en = 9;
	CHECK_EQ(sch_get_no_call_em_stop(CAP_FD, &en), 0);
	CHECK_EQ(en, 1);
	notes = 0;
	nstops = 0;
	CHECK_EQ(apply_one(id2), GS_OK);
	/* encoder 1 is stopped; capture (in both, and no-em-stop) is not */
	CHECK_EQ(nstops, 1);
	CHECK(stops[0] == ENC_FD);
	/* the old version waits for its jobs */
	CHECK_EQ(notes, 0);
	CHECK_EQ(gs_ver_by_id(id1)->state, VS_STOPPING);
	CHECK_EQ(gs_del_graph_version(id1), GS_OLD_VERSION_NOT_FINISH);
	{
		int ver = -1;

		CHECK_EQ(apply_one(id1), GS_OLD_VERSION_NOT_FINISH);
		(void)ver;
	}
	/* new version runs at once: its capture jobs are put alongside the old */
	CHECK(count_jobs(CAP_FD) >= GS_DEF_BUF_COUNT);
	for (i = 0; i < 3 * MAXQ && nputq; i++) {
		struct video_entity_job_t *j = putq[0];
		struct gs_job *gj = (struct gs_job *)j;

		if (gj->en->ver->id == id1)
			complete(j, JOB_STATUS_FINISH);
		else
			break;
	}
	/* jobs of version 1 may still be anywhere in the queue: finish them all */
	for (i = 0; i < nputq; ) {
		struct gs_job *gj = (struct gs_job *)putq[i];

		if (gj->en->ver->id == id1)
			complete(putq[i], JOB_STATUS_FINISH);
		else
			i++;
	}
	gs_deliver_notifications();
	CHECK_EQ(gs_ver_by_id(id1)->state, VS_FINISHED);
	CHECK_EQ(notes, 1);
	CHECK_EQ(note_id, id1);
	CHECK(note_priv == &priv_cookie);
	CHECK_EQ(fp[ms].notified_ver, 1);
	/* the tagged frame outlived its version, until untagged */
	CHECK_EQ(gs.rbs_live > 0, 1);
	CHECK(!gs_list_empty(&gs.orphans));
	CHECK_EQ(gs_del_graph_version(id1), GS_OK);
	CHECK_EQ(sch_set_reserve_tag(pa, 0), 0);
	CHECK(gs_list_empty(&gs.orphans));

	/* the empty version stops everything */
	id3 = gs_new_graph_version(g, 3);
	CHECK_EQ(apply_one(id3), GS_OK);
	complete_all();
	gs_deliver_notifications();
	CHECK_EQ(note_id, id2);
	CHECK_EQ(gs.jobs_live, 0);
	CHECK_EQ(module_refs, 0);	/* every job's module reference went with it */
	CHECK_EQ(gs.rbs_live, 0);
	CHECK_EQ(bufs_used(ms), 0);
	CHECK_EQ(gs_del_graph_version(id2), GS_OK);
	CHECK_EQ(gs_destroy_graph(g), GS_OK);
	CHECK_EQ(gs_destroy_buffer_pool(pools[0]), GS_OK);
	CHECK_EQ(ms_free_errors, 0);
}

static void test_timeout(void)
{
	GRAPH_HDL g;
	int ms, id1, id2;

	reset_world();
	id1 = build_cap_enc(&g, &ms, 1);
	CHECK_EQ(apply_one(id1), GS_OK);
	id2 = gs_new_graph_version(g, 2);
	notes = 0;
	CHECK_EQ(apply_one(id2), GS_OK);
	CHECK_EQ(notes, 0);				/* capture jobs are still out */
	now_ms += GS_VER_FINISH_MS + 10;
	gs_service();
	gs_deliver_notifications();
	CHECK_EQ(notes, 1);				/* given up waiting */
	CHECK_EQ(gs.forced, 1);
	CHECK_EQ(gs_del_graph_version(id1), GS_OLD_VERSION_NOT_FINISH);	/* jobs still out */
	complete_all();
	CHECK_EQ(gs_del_graph_version(id1), GS_OK);
	CHECK_EQ(bufs_used(ms), 0);
}

static void test_tick(void)
{
	BUFFER_POOL_HDL pools[4] = { 0 };
	struct video_entity_job_t *d;
	unsigned long long t;
	GRAPH_HDL g;
	int ms, id, ver_no = -1, i;

	reset_world();
	pools[0] = make_pool("disp", POOL_FIXED_SIZE, &ms);
	g = gs_create_graph(on_notify, NULL, "lv");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, DISP_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, DISP_FD, 25), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, ENC_FD, 25), GS_INTERNAL_ERROR);
	CHECK_EQ(gs_set_entity_mode(id, DISP_FD, MODE_FLOW_BY_TICK, 1, 0), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, DISP_FD, MODE_FLOW_BY_TICK, 5, 0), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_set_entity_mode(id, DISP_FD, 99, 1, 0), GS_INVALID_ARGUMENT);
	clock_ret = -1;					/* the display has no clock: simulated */
	CHECK_EQ(apply_one(id), GS_OK);
	CHECK_EQ(nclocks, 1);
	CHECK(clock_fds[0] == DISP_FD && clocks[0] != NULL);
	CHECK(gs.clk[0].sim);
	/* frames arrive, the display shows only on ticks, and the newest */
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(DISP_FD), 0);
	now_ms += 40;
	gs_service();
	CHECK_EQ(count_jobs(DISP_FD), 1);
	CHECK_EQ(gs_find_running_enode(DISP_FD)->cnt.skip, 1);
	CHECK_EQ(sch_get_timesync_ongoing_version(g, DISP_FD, &ver_no), 1);
	CHECK_EQ(ver_no, 1);
	CHECK_EQ(sch_get_timesync_ongoing_version(g, CAP_FD, &ver_no), 0);
	t = sch_query_current_tick_time(DISP_FD);
	CHECK_EQ(t, now_ms);
	CHECK_EQ(sch_query_current_tick_time(CAP_FD), 0);
	d = find_job(DISP_FD);
	complete(d, JOB_STATUS_FINISH);
	/* no new frame on the next tick: the last one is shown again */
	now_ms += 40;
	gs_service();
	CHECK_EQ(count_jobs(DISP_FD), 1);
	CHECK_EQ(gs_find_running_enode(DISP_FD)->cnt.repeat, 1);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	/* an entity clock: its ticks come through em's video_process_tick */
	for (i = 0; i < 3; i++) {
		complete_fd(CAP_FD, JOB_STATUS_FINISH);
		CHECK_EQ(gs_clock_tick(&gs.clk[0], 0, NULL), 0);
		complete_fd(DISP_FD, JOB_STATUS_FINISH);
	}
	CHECK_EQ(gs_clock_tick((void *)&ms, 0, NULL), 0);	/* unknown clock: ignored */
	/* the service runs at the simulated clock's next tick, not every GS_RETRY_MS */
	complete_all();
	gs_kick();
	CHECK(service_last_ms > GS_RETRY_MS && service_last_ms <= 40);
	/*
	 * an entity reporting every display frame (60 Hz, its own ms): gs ticks
	 * at the clock's 25 fps (fn_entity_clock_tick); the first report only
	 * sets the start
	 */
	{
		struct gs_clk *c = &gs.clk[0];
		unsigned int t0 = c->ticks, at = 5000;

		c->ent_seen = 0;
		c->ent_acc = 0;
		for (i = 0; i <= 60; i++) {
			CHECK_EQ(gs_clock_tick(c, at + (unsigned int)(i * 1000 / 60), NULL), 0);
			complete_all();
		}
		CHECK_EQ(c->ticks - t0, 25);
		/* a long pause gives one tick, not a burst */
		t0 = c->ticks;
		CHECK_EQ(gs_clock_tick(c, at + 60000, NULL), 0);
		CHECK_EQ(c->ticks - t0, 1);
		CHECK_EQ(gs_clock_tick(c, at + 60001, NULL), 0);
		CHECK_EQ(c->ticks - t0, 1);
		complete_all();
		/*
		 * a display at the clock's own rate, 30 Hz with whole-ms reports
		 * (33, 33, 34): every report from the second period on ticks
		 * (a tick owed by a report that passed two periods goes to the
		 * next one; it used to be dropped, 2 ticks for 3 frames)
		 */
		c->fps = 30;
		c->ent_seen = 0;
		c->ent_acc = 0;
		at = 70000;
		CHECK_EQ(gs_clock_tick(c, at, NULL), 0);
		t0 = c->ticks;
		for (i = 1; i <= 90; i++) {
			CHECK_EQ(gs_clock_tick(c, at + (unsigned int)(i * 100 / 3), NULL), 0);
			complete_all();
		}
		CHECK_EQ(c->ticks - t0, 89);
		/* a long pause still gives one tick and starts over */
		t0 = c->ticks;
		CHECK_EQ(gs_clock_tick(c, at + 90000, NULL), 0);
		CHECK_EQ(gs_clock_tick(c, at + 90001, NULL), 0);
		CHECK_EQ(c->ticks - t0, 1);
		c->fps = 25;
		complete_all();
	}
	/* stop: the clock is cleared at the display */
	nclocks = 0;
	CHECK_EQ(apply_one(gs_new_graph_version(g, 2)), GS_OK);
	CHECK_EQ(nclocks, 1);
	CHECK(clocks[0] == NULL);
	complete_all();
	gs_deliver_notifications();
	CHECK_EQ(gs.rbs_live, 0);
	CHECK_EQ(bufs_used(ms), 0);
}

/*
 * The frame a flow-by-tick node keeps only to repeat it does not count
 * against its buffer node's count, as the vendor's permit to put a
 * producer job (frames at the producer, ready or at consumers): with a
 * count of 2, a producer has two frames on the way while the display
 * repeats a third (the App's decoder output: max 2, real 3).
 */
/*
 * a capture -> display graph whose buffer node "c" has max 2 and real REAL
 * (0: none); frame A is shown (with RESERVE, reserved while on screen) and
 * the display keeps it for repeating
 */
static unsigned int tick_keep_pa;

static void tick_keep_graph(int real, int reserve)
{
	BUFFER_POOL_HDL pools[4] = { 0 };
	struct video_entity_job_t *d;
	GRAPH_HDL g;
	int ms, id;

	reset_world();
	pools[0] = make_pool("disp", POOL_FIXED_SIZE, &ms);
	g = gs_create_graph(on_notify, NULL, "lv");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, DISP_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK_EQ(gs_set_buffer_count(id, "c", 2, MAX_BUF_COUNT), GS_OK);
	if (real)
		CHECK_EQ(gs_set_buffer_count(id, "c", real, REAL_BUF_COUNT), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, DISP_FD, 25), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, DISP_FD, MODE_FLOW_BY_TICK, 1, 0), GS_OK);
	clock_ret = -1;
	CHECK_EQ(apply_one(id), GS_OK);
	CHECK_EQ(count_jobs(CAP_FD), 2);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	now_ms += 40;
	gs_service();
	CHECK_EQ(count_jobs(DISP_FD), 1);
	d = find_job(DISP_FD);
	tick_keep_pa = d->in_buf.buf[0].addr_pa;
	if (reserve)
		CHECK_EQ(sch_set_reserve_tag(tick_keep_pa, 1), 0);
	complete(d, JOB_STATUS_FINISH);
}

static void test_tick_keep(void)
{
	/* real equal to max, or none: the kept frame counts, as before */
	tick_keep_graph(2, 0);
	CHECK_EQ(count_jobs(CAP_FD), 1);
	complete_all();
	tick_keep_graph(0, 0);
	CHECK_EQ(count_jobs(CAP_FD), 1);
	complete_all();
	/* a reserved kept frame counts until its reservation goes */
	tick_keep_graph(3, 1);
	CHECK_EQ(count_jobs(CAP_FD), 1);
	CHECK_EQ(sch_set_reserve_tag(tick_keep_pa, 0), 0);
	gs_kick();
	CHECK_EQ(count_jobs(CAP_FD), 2);
	complete_all();
	/* max 2, real 3: the kept frame is the third */
	tick_keep_graph(3, 0);
	CHECK_EQ(count_jobs(CAP_FD), 2);
	/* both on the way done: the count is reached (A kept, B and C ready) */
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(CAP_FD), 0);
	/* the next tick shows C and drops B; once shown, A goes and two more start */
	now_ms += 40;
	gs_service();
	CHECK_EQ(gs_find_running_enode(DISP_FD)->cnt.skip, 1);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(CAP_FD), 2);
	complete_all();
}

static void test_group_modes(void)
{
	BUFFER_POOL_HDL pools[4] = { 0 };
	struct video_entity_job_t *r;
	GRAPH_HDL g;
	int ms, id;

	reset_world();
	pools[0] = make_pool("p", POOL_FIXED_SIZE, &ms);
	g = gs_create_graph(on_notify, NULL, "grp");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, VPE_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK_EQ(gs_add_link(id, CAP_FD, VPE2_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK_EQ(gs_set_entity_group_action(id, VPE_FD, 0xF1000001, 1), GS_OK);
	CHECK_EQ(gs_set_entity_group_action(id, VPE2_FD, 0xF1000001, 2), GS_OK);
	CHECK_EQ(gs_set_entity_group_action(id, BAD_FD, 1, 1), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_set_buffer_count(id, "c", 1, MAX_BUF_COUNT), GS_OK);
	CHECK_EQ(apply_one(id), GS_OK);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	/* both vpes take the frame in one chain, the higher priority first */
	CHECK_EQ(count_jobs(VPE2_FD), 1);
	CHECK_EQ(count_jobs(VPE_FD), 0);
	r = find_job(VPE2_FD);
	CHECK(r->next_job != NULL && (ENTITY_FD)r->next_job->fd == VPE_FD);
	CHECK_EQ(r->group_id, (int)0xF1000001);
	complete(r, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(CAP_FD), 1);
	CHECK_EQ(bufs_used(ms), 1);

	/* a direct-callback node takes frames without jobs */
	reset_world();
	pools[0] = make_pool("p", POOL_FIXED_SIZE, &ms);
	g = gs_create_graph(on_notify, NULL, "dcb");
	id = gs_new_graph_version(g, 1);
	CHECK_EQ(gs_add_link(id, CAP_FD, ENC_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, ENC_FD, MODE_ENODE_STATUS, ENODE_DIRECT_CB, 0), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, ENC_FD, MODE_ENODE_STATUS, 7, 0), GS_INVALID_ARGUMENT);
	CHECK_EQ(gs_set_entity_mode(id, ENC_FD, MODE_DO_NOT_CARE_CALLBACK_FAIL, 1, 0), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, ENC_FD, MODE_JOB_FLOW_PRIORITY, PRIO_HIGH, 0), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, ENC_FD, MODE_ACCEPT_DIFF_VER_INPUT, 1, 0), GS_OK);
	CHECK_EQ(apply_one(id), GS_OK);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(ENC_FD), 0);
	CHECK_EQ(gs_find_running_enode(ENC_FD)->cnt.dircb, 1);
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT);

	/* a non-blocking vpe with no output buffers skips frames instead of waiting */
	reset_world();
	pools[0] = make_pool("p", POOL_FIXED_SIZE, &ms);
	pools[1] = NULL;
	{
		BUFFER_POOL_HDL p2[4] = { 0 };
		int ms2;

		p2[0] = make_pool("q", POOL_FIXED_SIZE, &ms2);
		fp[ms2].nbuf = 0;
		g = gs_create_graph(on_notify, NULL, "nb");
		id = gs_new_graph_version(g, 1);
		CHECK_EQ(gs_add_link(id, CAP_FD, VPE_FD, pools, &tmpl, "c", NULL), GS_OK);
		CHECK_EQ(gs_add_link(id, VPE_FD, ENC_FD, p2, &tmpl, "v", NULL), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, VPE_FD, MODE_ENTITY_NON_BLOCKING, 1, 0), GS_OK);
		CHECK_EQ(apply_one(id), GS_OK);
		complete_fd(CAP_FD, JOB_STATUS_FINISH);
		CHECK_EQ(count_jobs(VPE_FD), 0);
		CHECK_EQ(gs_find_running_enode(VPE_FD)->cnt.skip, 1);
		CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT);
	}
	complete_all();
}

/* the clock (gs.clk index) of fd */
static struct gs_clk *clk_of(ENTITY_FD fd)
{
	int i;

	for (i = 0; i < GS_MAX_CLOCKS; i++)
		if (gs.clk[i].used && gs.clk[i].fd == fd)
			return &gs.clk[i];
	return NULL;
}

/* 40 ms of an entity clock's own time (one period at 25 fps): one gs tick */
static void etick(struct gs_clk *c)
{
	if (!c->ent_seen)
		CHECK_EQ(gs_clock_tick(c, 0, NULL), 0);	/* the first report sets the start */
	CHECK_EQ(gs_clock_tick(c, c->ent_last + 40, NULL), 0);
}

static int chain_len(struct video_entity_job_t *r)
{
	int n = 0;

	for (; r; r = r->next_job)
		n++;
	return n;
}

/*
 * A display's video windows (the vendor's liveview: one vpe per camera,
 * all writing the display's input frame "d", one group): the vpes write
 * the same frame, their jobs go to em as one chain once every member had
 * its turn; a member without a first frame yet does not hold the others
 * back (MODE_NEED_INBUF: the vendor's draw from the first tick on); on
 * each tick a member without a new frame repeats its last one; one whose turn has not come is waited for up to
 * GS_GROUP_TIMEOUT_MS, and the frame is the display's when all are done.
 */
static void test_group_frame(void)
{
	BUFFER_POOL_HDL pc[4] = { 0 }, pd[4] = { 0 };
	static const ENTITY_FD vpe[3] = { VPE_FD, VPE2_FD, VPE3_FD };
	static const ENTITY_FD cap[3] = { CAP_FD, CAP2_FD, CAP3_FD };
	struct video_entity_job_t *r, *x;
	struct gs_clk *cd, *c3;
	unsigned int pa;
	GRAPH_HDL g;
	int msc, msd, id, i;

	reset_world();
	pc[0] = make_pool("cap", POOL_FIXED_SIZE, &msc);
	pd[0] = make_pool("disp", POOL_FIXED_SIZE, &msd);
	g = gs_create_graph(on_notify, NULL, "lv16");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	for (i = 0; i < 3; i++) {
		char bn[16];

		snprintf(bn, sizeof(bn), "c%d", i);
		CHECK_EQ(gs_add_link(id, cap[i], vpe[i], pc, &tmpl, bn, NULL), GS_OK);
		CHECK_EQ(gs_add_link(id, vpe[i], DISP_FD, pd, &tmpl, "d", NULL), GS_OK);
		CHECK_EQ(gs_set_buffer_count(id, bn, 2, MAX_BUF_COUNT), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_FLOW_BY_TICK, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_NEED_INBUF, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_TICK_ONE_JOB, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_group_action(id, vpe[i], 0x2010000, i == 1 ? 2 : 1), GS_OK);
	}
	CHECK_EQ(gs_set_buffer_count(id, "d", 3, MAX_BUF_COUNT), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, DISP_FD, 25), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, DISP_FD, MODE_FLOW_BY_TICK, 1, 0), GS_OK);
	clock_ret = 0;					/* entity clocks: ticked by the test */
	CHECK_EQ(apply_one(id), GS_OK);
	cd = clk_of(DISP_FD);
	CHECK(cd != NULL);

	/*
	 * two cameras have a frame, the third not yet: the first tick draws
	 * the two (one chain, one frame), as the vendor's, which does not wait
	 */
	CHECK_EQ(complete_fd(cap[0], JOB_STATUS_FINISH), 0);
	CHECK_EQ(complete_fd(cap[1], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(count_jobs(VPE2_FD), 1);		/* the higher group priority first */
	CHECK_EQ(count_jobs(VPE_FD) + count_jobs(VPE3_FD), 0);
	r = find_job(VPE2_FD);
	CHECK_EQ(chain_len(r), 2);
	CHECK_EQ(r->next_job->out_buf.buf[0].addr_pa, r->out_buf.buf[0].addr_pa);
	CHECK_EQ(bufs_used(msd), 1);
	CHECK_EQ(gs.grp_put, 1);
	pa = r->out_buf.buf[0].addr_pa;
	complete(r, JOB_STATUS_FINISH);
	/*
	 * the frame is the display's at its next tick; on the same tick the
	 * third camera's first frame and the others' last ones again go into
	 * the next frame, one chain (the vendor's VPE runs on every tick, not
	 * per frame)
	 */
	CHECK_EQ(complete_fd(cap[2], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(count_jobs(DISP_FD), 1);
	CHECK_EQ(find_job(DISP_FD)->in_buf.buf[0].addr_pa, pa);
	r = find_job(VPE2_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 3);
	CHECK(r->out_buf.buf[0].addr_pa != pa);
	for (x = r->next_job; x; x = x->next_job)
		CHECK_EQ(x->out_buf.buf[0].addr_pa, r->out_buf.buf[0].addr_pa);
	CHECK_EQ(gs_find_running_enode(VPE_FD)->cnt.repeat, 1);
	CHECK_EQ(gs_find_running_enode(VPE2_FD)->cnt.repeat, 1);
	CHECK_EQ(gs_find_running_enode(VPE3_FD)->cnt.repeat, 0);
	CHECK_EQ(gs.grp_put, 2);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);

	/* only camera 2 has a new frame: the others repeat their last one */
	CHECK_EQ(complete_fd(CAP2_FD, JOB_STATUS_FINISH), 0);
	etick(cd);
	r = find_job(VPE2_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 3);
	CHECK_EQ(gs_find_running_enode(VPE_FD)->cnt.repeat, 2);
	CHECK_EQ(gs_find_running_enode(VPE2_FD)->cnt.repeat, 1);	/* its new frame */
	CHECK_EQ(gs_find_running_enode(VPE3_FD)->cnt.repeat, 1);
	CHECK_EQ(gs.grp_put, 3);
	CHECK_EQ(gs.grp_timeout, 0);
	complete(r, JOB_STATUS_FINISH);
	complete_all();

	/* a member on a clock of its own: the others wait for its turn */
	reset_world();
	pc[0] = make_pool("cap", POOL_FIXED_SIZE, &msc);
	pd[0] = make_pool("disp", POOL_FIXED_SIZE, &msd);
	g = gs_create_graph(on_notify, NULL, "lv16");
	id = gs_new_graph_version(g, 1);
	for (i = 0; i < 3; i++) {
		char bn[16];

		snprintf(bn, sizeof(bn), "c%d", i);
		CHECK_EQ(gs_add_link(id, cap[i], vpe[i], pc, &tmpl, bn, NULL), GS_OK);
		CHECK_EQ(gs_add_link(id, vpe[i], DISP_FD, pd, &tmpl, "d", NULL), GS_OK);
		CHECK_EQ(gs_set_buffer_count(id, bn, 2, MAX_BUF_COUNT), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_FLOW_BY_TICK, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_NEED_INBUF, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_group_action(id, vpe[i], 0x2010000, 1), GS_OK);
	}
	CHECK_EQ(gs_set_reference_clock(id, DISP_FD, 25), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, VPE3_FD, 25), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, DISP_FD, MODE_FLOW_BY_TICK, 1, 0), GS_OK);
	clock_ret = 0;
	CHECK_EQ(apply_one(id), GS_OK);
	cd = clk_of(DISP_FD);
	c3 = clk_of(VPE3_FD);
	CHECK(cd != NULL && c3 != NULL && cd != c3);
	for (i = 0; i < 3; i++)
		CHECK_EQ(complete_fd(cap[i], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(count_jobs(VPE_FD) + count_jobs(VPE2_FD), 0);	/* held for vpe 3 */
	etick(c3);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 3);
	CHECK_EQ(bufs_used(msd), 1);
	complete(r, JOB_STATUS_FINISH);
	/* vpe 3's turn does not come: the others go after the timeout */
	CHECK_EQ(complete_fd(CAP_FD, JOB_STATUS_FINISH), 0);
	CHECK_EQ(complete_fd(CAP2_FD, JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(count_jobs(VPE_FD), 0);
	now_ms += GS_GROUP_TIMEOUT_MS - 1;
	gs_service();
	CHECK_EQ(count_jobs(VPE_FD), 0);
	now_ms += 1;
	gs_service();
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 2);
	CHECK_EQ(gs.grp_timeout, 1);
	complete(r, JOB_STATUS_FINISH);
	/* a version switch fails the jobs still held and frees their frame */
	CHECK_EQ(complete_fd(CAP_FD, JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(count_jobs(VPE_FD), 0);
	CHECK_EQ(apply_one(gs_new_graph_version(g, 2)), GS_OK);
	CHECK(gs_list_empty(&gs.groups));
	complete_all();
	gs_deliver_notifications();
	CHECK_EQ(gs.rbs_live, 0);
	CHECK_EQ(bufs_used(msd), 0);
	CHECK_EQ(bufs_used(msc), 0);
}

/* a window's (vpe's) queued job, writing frame pa */
static struct video_entity_job_t *find_job_out(ENTITY_FD fd, unsigned int pa)
{
	int i;

	for (i = 0; i < nputq; i++)
		if ((ENTITY_FD)putq[i]->fd == fd && putq[i]->out_buf.buf[0].addr_pa == pa)
			return putq[i];
	return NULL;
}

/*
 * Keep-frame: the display's frame starts as a copy of the newest one done
 * and only windows with something new are drawn: the copy first, then the
 * chain; a tick with nothing new puts nothing; a failed copy leaves the
 * windows it would have carried to be drawn on the next tick; keep_refresh
 * draws an unchanged window again; no engine, a copy never done, keep off
 * and a version switch with a copy out.
 */
static void test_keep_frame(void)
{
	BUFFER_POOL_HDL pc[4] = { 0 }, pd[4] = { 0 };
	static const ENTITY_FD vpe[3] = { VPE_FD, VPE2_FD, VPE3_FD };
	static const ENTITY_FD cap[3] = { CAP_FD, CAP2_FD, CAP3_FD };
	struct video_entity_job_t *r;
	struct gs_enode *w[3];
	unsigned int pa1, pa2, used;
	struct gs_bnode *d;
	struct gs_clk *cd;
	GRAPH_HDL g;
	int msc, msd, id, i;

	reset_world();
	keep_on = 1;
	pc[0] = make_pool("cap", POOL_FIXED_SIZE, &msc);
	pd[0] = make_pool("disp", POOL_FIXED_SIZE, &msd);
	g = gs_create_graph(on_notify, NULL, "kf");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	for (i = 0; i < 3; i++) {
		char bn[16];

		snprintf(bn, sizeof(bn), "c%d", i);
		CHECK_EQ(gs_add_link(id, cap[i], vpe[i], pc, &tmpl, bn, NULL), GS_OK);
		CHECK_EQ(gs_add_link(id, vpe[i], DISP_FD, pd, &tmpl, "d", NULL), GS_OK);
		CHECK_EQ(gs_set_buffer_count(id, bn, 2, MAX_BUF_COUNT), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_FLOW_BY_TICK, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_NEED_INBUF, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_DO_NOT_CARE_CALLBACK_FAIL, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_group_action(id, vpe[i], 0x2010000, 1), GS_OK);
	}
	CHECK_EQ(gs_set_buffer_count(id, "d", 3, MAX_BUF_COUNT), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, DISP_FD, 25), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, DISP_FD, MODE_FLOW_BY_TICK, 1, 0), GS_OK);
	clock_ret = 0;
	CHECK_EQ(apply_one(id), GS_OK);
	cd = clk_of(DISP_FD);
	CHECK(cd != NULL);
	for (i = 0; i < 3; i++)
		w[i] = gs_find_running_enode(vpe[i]);
	d = gs_find_bnode(w[0]->ver, "d");
	CHECK(d != NULL && d->kf);

	/* the first frame: no frame to copy, the two windows with a picture drawn */
	CHECK_EQ(complete_fd(cap[0], JOB_STATUS_FINISH), 0);
	CHECK_EQ(complete_fd(cap[1], JOB_STATUS_FINISH), 0);
	etick(cd);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 2);
	CHECK_EQ(ncopyq, 0);
	pa1 = r->out_buf.buf[0].addr_pa;
	/* what em gave the scaler: a 32x16 YUV420 frame (768 bytes of the 4 KiB buffer) */
	r->in_prop.p[0].id = ID_DST_BG_DIM;
	r->in_prop.p[0].value = 32 << 16 | 16;
	r->in_prop.p[1].id = ID_DST_FMT;
	r->in_prop.p[1].value = 0x10;
	r->in_prop.p[2].id = 0;
	complete(r, JOB_STATUS_FINISH);

	/*
	 * camera 3's first picture: the next frame is a copy of the first, and
	 * only window 3 is drawn into it, after the copy
	 */
	CHECK_EQ(complete_fd(cap[2], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(find_job(DISP_FD)->in_buf.buf[0].addr_pa, pa1);
	CHECK_EQ(count_jobs(VPE_FD) + count_jobs(VPE2_FD) + count_jobs(VPE3_FD), 0);
	CHECK_EQ(ncopyq, 1);
	CHECK_EQ(copyq[0]->n, 1);
	CHECK_EQ(copyq[0]->seg[0].src_pa, pa1);
	CHECK_EQ(copyq[0]->seg[0].width, 768);	/* window 2's place unknown: whole */
	CHECK_EQ(copyq[0]->seg[0].height, 0);
	pa2 = copyq[0]->seg[0].dst_pa;
	CHECK(pa2 != pa1);
	CHECK_EQ(w[0]->cnt.kept, 1);
	CHECK_EQ(w[1]->cnt.kept, 1);
	CHECK_EQ(w[0]->cnt.repeat + w[1]->cnt.repeat, 0);
	copy_finish(1);
	CHECK_EQ(gs.kf_copies, 1);
	r = find_job_out(VPE3_FD, pa2);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 1);
	complete(r, JOB_STATUS_FINISH);
	CHECK_EQ(complete_fd(DISP_FD, JOB_STATUS_FINISH), 0);

	/* nothing new: no job, no frame; the display shows the second one on */
	used = bufs_used(msd);
	etick(cd);
	CHECK_EQ(count_jobs(VPE_FD) + count_jobs(VPE2_FD) + count_jobs(VPE3_FD), 0);
	CHECK_EQ(ncopyq, 0);
	CHECK_EQ(bufs_used(msd), used);
	CHECK_EQ(find_job(DISP_FD)->in_buf.buf[0].addr_pa, pa2);
	for (i = 0; i < 3; i++)
		CHECK_EQ(w[i]->cnt.kept, i < 2 ? 2 : 1);
	CHECK_EQ(complete_fd(DISP_FD, JOB_STATUS_FINISH), 0);

	/* camera 2 new, the copy fails: windows 1 and 3 are drawn on the next tick */
	CHECK_EQ(complete_fd(cap[1], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(ncopyq, 1);
	copy_finish(0);
	CHECK_EQ(gs.kf_copy_fail, 1);
	r = find_job(VPE2_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 1);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	etick(cd);
	CHECK_EQ(ncopyq, 1);			/* window 2 kept from that frame */
	copy_finish(1);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 2);
	CHECK_EQ(count_jobs(VPE2_FD), 0);
	CHECK_EQ(w[0]->cnt.repeat, 1);
	CHECK_EQ(w[2]->cnt.repeat, 1);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);

	/* a window job that failed (passed on as done) is not kept: drawn again */
	CHECK_EQ(complete_fd(cap[0], JOB_STATUS_FINISH), 0);
	etick(cd);
	copy_finish(1);
	complete(find_job(VPE_FD), JOB_STATUS_FAIL);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	etick(cd);
	copy_finish(1);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 1);
	CHECK_EQ(w[0]->cnt.repeat, 2);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);

	/* keep_refresh: windows unchanged that long are drawn again, no copy needed */
	keep_refresh = 100;
	now_ms += 100;
	etick(cd);
	CHECK_EQ(ncopyq, 0);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 3);
	CHECK_EQ(gs.kf_nocopy, 1);
	/* the windows' places: a 32x16 frame, window 1 top left, 2 top right, 3 bottom left */
	{
		struct video_entity_job_t *x;

		for (x = r; x; x = x->next_job) {
			int k = (ENTITY_FD)x->fd == VPE_FD ? 0 : (ENTITY_FD)x->fd == VPE2_FD ? 1 : 2;

			x->in_prop.p[0].id = ID_DST_BG_DIM;
			x->in_prop.p[0].value = 32 << 16 | 16;
			x->in_prop.p[1].id = ID_DST_FMT;
			x->in_prop.p[1].value = 0x10;
			x->in_prop.p[2].id = ID_DST_XY;
			x->in_prop.p[2].value = (k == 1 ? 16u : 0u) << 16 | (k == 2 ? 8u : 0u);
			x->in_prop.p[3].id = ID_DST_DIM;
			x->in_prop.p[3].value = 16 << 16 | 8;
			x->in_prop.p[4].id = 0;
		}
	}
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	keep_refresh = 0;

	/* no engine: the chain goes at once, without a copy */
	copy_ret = -1;
	CHECK_EQ(complete_fd(cap[0], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(ncopyq, 0);
	CHECK_EQ(gs.kf_copy_fail, 2);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 1);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	copy_ret = 0;
	etick(cd);				/* windows 2 and 3 were not carried over */
	/* window 1 is: its block only, luma and chroma */
	CHECK_EQ(ncopyq, 1);
	CHECK_EQ(copyq[0]->n, 2);
	CHECK_EQ(copyq[0]->seg[0].width, 16);
	CHECK_EQ(copyq[0]->seg[0].height, 8);
	CHECK_EQ(copyq[0]->seg[0].lineoffset, 32);
	CHECK_EQ(copyq[0]->seg[1].height, 4);
	CHECK_EQ(copyq[0]->seg[1].src_pa - copyq[0]->seg[0].src_pa, 32 * 16);
	copy_finish(1);
	CHECK_EQ(gs.kf_rect_copies, 1);
	r = find_job(VPE2_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 2);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);

	/*
	 * a copy the engine never finishes: its chain goes after
	 * GS_COPY_TIMEOUT_MS. Windows 2 and 3 keep theirs: two blocks (top
	 * right, bottom left: no common side), luma and chroma each
	 */
	CHECK_EQ(complete_fd(cap[0], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(ncopyq, 1);
	CHECK_EQ(copyq[0]->n, 4);
	now_ms += GS_COPY_TIMEOUT_MS - 1;
	gs_service();
	CHECK_EQ(count_jobs(VPE_FD), 0);
	now_ms += 1;
	gs_service();
	CHECK_EQ(count_jobs(VPE_FD), 1);
	CHECK_EQ(gs.kf_copy_fail, 3);
	CHECK_EQ(gs.kf_dead, 1);		/* an engine that stalls: off */
	copy_finish(1);				/* late: only freed, with the frames it held */
	CHECK_EQ(count_jobs(VPE_FD), 1);
	CHECK_EQ(gs.kf_copies, 5);		/* the late one counted as failed */
	complete(find_job(VPE_FD), JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	etick(cd);				/* off: every window drawn */
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 3);
	CHECK_EQ(ncopyq, 0);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	gs.kf_dead = 0;				/* as a module reload */

	/* keep_frame off: every window on every tick, as the vendor */
	keep_on = 0;
	etick(cd);
	CHECK_EQ(ncopyq, 0);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 3);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	keep_on = 1;
	etick(cd);				/* on again: the stamps still hold */
	CHECK_EQ(count_jobs(VPE_FD) + count_jobs(VPE2_FD) + count_jobs(VPE3_FD), 0);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);

	/*
	 * windows that overlap are drawn every tick, in their order: window 2
	 * moved over window 1 is drawn again with it, window 3 is still kept
	 */
	w[1]->kf_x = 8;
	CHECK_EQ(complete_fd(cap[0], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(ncopyq, 1);
	copy_finish(1);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 2);
	CHECK_EQ(count_jobs(VPE3_FD), 0);
	complete(r, JOB_STATUS_FINISH);
	complete_fd(DISP_FD, JOB_STATUS_FINISH);
	w[1]->kf_x = 16;

	/* a version switch while a copy is out: the chain goes after it, all is freed */
	CHECK_EQ(complete_fd(cap[0], JOB_STATUS_FINISH), 0);
	etick(cd);
	CHECK_EQ(ncopyq, 1);
	CHECK_EQ(apply_one(gs_new_graph_version(g, 2)), GS_OK);
	copy_finish(1);
	complete_all();
	gs_deliver_notifications();
	CHECK_EQ(gs.rbs_live, 0);
	CHECK_EQ(bufs_used(msd), 0);
	CHECK_EQ(bufs_used(msc), 0);
	CHECK(gs_list_empty(&gs.copies));
}

/* the queued job of fd whose input frame is at pa */
static struct video_entity_job_t *find_job_in(ENTITY_FD fd, unsigned int pa)
{
	int i;

	for (i = 0; i < nputq; i++)
		if ((ENTITY_FD)putq[i]->fd == fd && putq[i]->in_buf.buf[0].addr_pa == pa)
			return putq[i];
	return NULL;
}

/*
 * The display holds every frame of its input (3: the one shown, the one
 * latched for the next frame, a queued one) when a tick comes: the tick is
 * not lost. The windows are drawn into the frame the display gives back,
 * as soon as it does (its callback comes after its frame-end report), not
 * a whole tick later. A tick while the windows' previous chain is still
 * out is dropped by all of them (the vendor's time-sync skips a source
 * whose run buffer before is not done); the next takes camera 0's newest
 * frame.
 */
static void test_tick_waits(void)
{
	BUFFER_POOL_HDL pc[4] = { 0 }, pd[4] = { 0 };
	static const ENTITY_FD vpe[3] = { VPE_FD, VPE2_FD, VPE3_FD };
	static const ENTITY_FD cap[3] = { CAP_FD, CAP2_FD, CAP3_FD };
	struct video_entity_job_t *r, *x;
	unsigned int pa[3], kpa = 0;
	struct gs_enode *e1;
	struct gs_clk *cd;
	GRAPH_HDL g;
	int msc, msd, id, i;

	reset_world();
	pc[0] = make_pool("cap", POOL_FIXED_SIZE, &msc);
	pd[0] = make_pool("disp", POOL_FIXED_SIZE, &msd);
	g = gs_create_graph(on_notify, NULL, "lv");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	for (i = 0; i < 3; i++) {
		char bn[16];

		snprintf(bn, sizeof(bn), "c%d", i);
		CHECK_EQ(gs_add_link(id, cap[i], vpe[i], pc, &tmpl, bn, NULL), GS_OK);
		CHECK_EQ(gs_add_link(id, vpe[i], DISP_FD, pd, &tmpl, "d", NULL), GS_OK);
		CHECK_EQ(gs_set_buffer_count(id, bn, 2, MAX_BUF_COUNT), GS_OK);
		/* the modes vpd gives the NBD Apps' liveview vpes */
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_FLOW_BY_TICK, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_NEED_INBUF, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_TICK_ONE_JOB, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_group_action(id, vpe[i], 0x2040000, 1), GS_OK);
	}
	CHECK_EQ(gs_set_buffer_count(id, "d", 3, MAX_BUF_COUNT), GS_OK);
	/* the display's clock; the display itself takes frames as they come */
	CHECK_EQ(gs_set_reference_clock(id, DISP_FD, 25), GS_OK);
	clock_ret = 0;
	CHECK_EQ(apply_one(id), GS_OK);
	cd = clk_of(DISP_FD);
	CHECK(cd != NULL);
	e1 = gs_find_running_enode(VPE_FD);
	for (i = 0; i < 3; i++)
		CHECK_EQ(complete_fd(cap[i], JOB_STATUS_FINISH), 0);

	/* three ticks: three frames, all of them at the display, which keeps them */
	for (i = 0; i < 3; i++) {
		etick(cd);
		r = find_job(VPE_FD);
		CHECK(r != NULL);
		CHECK_EQ(chain_len(r), 3);
		pa[i] = r->out_buf.buf[0].addr_pa;
		complete(r, JOB_STATUS_FINISH);
		CHECK(find_job_in(DISP_FD, pa[i]) != NULL);
	}
	CHECK_EQ(bufs_used(msd), 3);
	CHECK_EQ(e1->cnt.tick, 3);
	/* a tick with no frame free: no job, the tick is due still */
	etick(cd);
	CHECK_EQ(count_jobs(VPE_FD), 0);
	CHECK_EQ(e1->cnt.tick, 3);
	CHECK(e1->tick_due && e1->cnt.tick_wait >= 1);
	/* the display lets the oldest go: the windows are drawn into it at once */
	complete(find_job_in(DISP_FD, pa[0]), JOB_STATUS_FINISH);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 3);
	CHECK_EQ(r->out_buf.buf[0].addr_pa, pa[0]);
	CHECK_EQ(e1->cnt.tick, 4);
	CHECK(!e1->tick_due);
	CHECK_EQ(gs.grp_timeout, 0);

	/*
	 * a tick while that chain is still out is dropped by every window (the
	 * vendor skips a source whose run buffer before is not done), even
	 * camera 0 with a new frame: no second chain, nothing left due
	 */
	CHECK_EQ(complete_fd(CAP_FD, JOB_STATUS_FINISH), 0);
	CHECK(e1->keep != NULL);
	kpa = e1->keep->info.buf[0].addr_pa;
	etick(cd);
	CHECK_EQ(count_jobs(VPE_FD), 1);
	CHECK(!e1->tick_due);
	CHECK_EQ(e1->cnt.tick_drop, 1);
	CHECK_EQ(gs_find_running_enode(VPE3_FD)->cnt.tick_drop, 1);
	/* the chain comes back: its frame goes to the display, which now holds 3 again */
	complete(r, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(VPE_FD), 0);
	CHECK(find_job_in(DISP_FD, pa[0]) != NULL);
	/* the next tick waits for a frame; the display lets one go: camera 0's new frame, the others again */
	etick(cd);
	CHECK_EQ(count_jobs(VPE_FD), 0);
	CHECK(e1->tick_due);
	complete(find_job_in(DISP_FD, pa[1]), JOB_STATUS_FINISH);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 3);
	CHECK_EQ(r->out_buf.buf[0].addr_pa, pa[1]);
	for (x = r; x; x = x->next_job)
		if ((ENTITY_FD)x->fd == VPE_FD)
			CHECK(x->in_buf.buf[0].addr_pa != kpa);
	CHECK_EQ(e1->cnt.repeat, 3);			/* ticks 2, 3, 4 */
	CHECK_EQ(gs_find_running_enode(VPE2_FD)->cnt.repeat, 4);
	CHECK_EQ(e1->cnt.tick, 6);			/* the dropped one counted */
	CHECK_EQ(gs.grp_timeout, 0);
	complete(r, JOB_STATUS_FINISH);
	complete_all();
	CHECK_EQ(apply_one(gs_new_graph_version(g, 2)), GS_OK);
	complete_all();
	gs_deliver_notifications();
	CHECK_EQ(gs.rbs_live, 0);
	CHECK_EQ(bufs_used(msd), 0);
}

/*
 * One camera on a many-window layout (the 32-bit NBD App's 25/36 split
 * with one camera, the 64-bit App's 1+5 with one): the windows without a
 * camera never get a frame. The camera's window is drawn from its first
 * frame on, on every tick; the empty ones do not hold it back (as the
 * vendor's: no TICK_WAIT hold, a direct callback for each empty window).
 */
static void test_one_of_n_windows(void)
{
	BUFFER_POOL_HDL pc[4] = { 0 }, pd[4] = { 0 };
	static const ENTITY_FD vpe[3] = { VPE_FD, VPE2_FD, VPE3_FD };
	static const ENTITY_FD cap[3] = { CAP_FD, CAP2_FD, CAP3_FD };
	struct video_entity_job_t *r;
	struct gs_clk *cd;
	GRAPH_HDL g;
	int msc, msd, id, i;

	reset_world();
	pc[0] = make_pool("cap", POOL_FIXED_SIZE, &msc);
	pd[0] = make_pool("disp", POOL_FIXED_SIZE, &msd);
	g = gs_create_graph(on_notify, NULL, "lv32");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	for (i = 0; i < 3; i++) {
		char bn[16];

		snprintf(bn, sizeof(bn), "c%d", i);
		CHECK_EQ(gs_add_link(id, cap[i], vpe[i], pc, &tmpl, bn, NULL), GS_OK);
		CHECK_EQ(gs_add_link(id, vpe[i], DISP_FD, pd, &tmpl, "d", NULL), GS_OK);
		CHECK_EQ(gs_set_buffer_count(id, bn, 2, MAX_BUF_COUNT), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_FLOW_BY_TICK, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_NEED_INBUF, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_mode(id, vpe[i], MODE_TICK_ONE_JOB, 1, 0), GS_OK);
		CHECK_EQ(gs_set_entity_group_action(id, vpe[i], 0x2010000, 1), GS_OK);
	}
	CHECK_EQ(gs_set_buffer_count(id, "d", 3, MAX_BUF_COUNT), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, DISP_FD, 25), GS_OK);
	clock_ret = 0;
	CHECK_EQ(apply_one(id), GS_OK);
	cd = clk_of(DISP_FD);
	CHECK(cd != NULL);

	/*
	 * only camera 0 sends; the empty windows' captures never finish.
	 * Before its first frame a tick puts nothing; two frames before the
	 * next tick: the newer is drawn, the older dropped
	 */
	now_ms += 40;
	etick(cd);
	CHECK_EQ(count_jobs(VPE_FD) + count_jobs(VPE2_FD) + count_jobs(VPE3_FD), 0);
	CHECK_EQ(complete_fd(CAP_FD, JOB_STATUS_FINISH), 0);
	CHECK_EQ(complete_fd(CAP_FD, JOB_STATUS_FINISH), 0);
	now_ms += 40;
	etick(cd);
	CHECK_EQ(gs_find_running_enode(VPE_FD)->cnt.skip, 1);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 1);
	CHECK_EQ(count_jobs(VPE2_FD) + count_jobs(VPE3_FD), 0);
	CHECK_EQ(gs.grp_timeout, 0);
	complete(r, JOB_STATUS_FINISH);
	/* from now on every tick: its new frame or its last one again */
	for (i = 0; i < 5; i++) {
		if (i == 2)
			CHECK_EQ(complete_fd(CAP_FD, JOB_STATUS_FINISH), 0);
		now_ms += 40;
		etick(cd);
		r = find_job(VPE_FD);
		CHECK(r != NULL);
		CHECK_EQ(chain_len(r), 1);
		complete(r, JOB_STATUS_FINISH);
		complete_fd(DISP_FD, JOB_STATUS_FINISH);
	}
	CHECK(gs_find_running_enode(VPE_FD)->cnt.repeat >= 3);
	CHECK_EQ(gs.grp_timeout, 0);
	/* a second camera that starts later is drawn too, without waiting */
	CHECK_EQ(complete_fd(CAP2_FD, JOB_STATUS_FINISH), 0);
	now_ms += 40;
	etick(cd);
	r = find_job(VPE_FD);
	CHECK(r != NULL);
	CHECK_EQ(chain_len(r), 2);
	complete(r, JOB_STATUS_FINISH);
	CHECK_EQ(apply_one(gs_new_graph_version(g, 2)), GS_OK);
	complete_all();
	gs_deliver_notifications();
	CHECK_EQ(gs.rbs_live, 0);
	CHECK_EQ(bufs_used(msd), 0);
}

#define DISP1_FD	EM_FD(TYPE_DISPLAY1, 0, 0, 0)

/*
 * two displays in one version, each with its reference clock: a window
 * (flow-by-tick, no clock of its own) follows the clock of the display it
 * feeds, through an on-site osg too, not the version's first clock
 */
static void test_two_displays(void)
{
	BUFFER_POOL_HDL pools[4] = { 0 };
	struct gs_clk *c0, *c1;
	GRAPH_HDL g;
	int ms, id;

	reset_world();
	pools[0] = make_pool("p", POOL_FIXED_SIZE, &ms);
	g = gs_create_graph(on_notify, NULL, "2disp");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, VPE_FD, pools, &tmpl, "c0", NULL), GS_OK);
	CHECK_EQ(gs_add_link(id, VPE_FD, DISP_FD, pools, &tmpl, "d0", NULL), GS_OK);
	CHECK_EQ(gs_add_link(id, CAP2_FD, VPE2_FD, pools, &tmpl, "c1", NULL), GS_OK);
	CHECK_EQ(gs_add_link(id, VPE2_FD, OSG_FD, pools, &tmpl, "d1", NULL), GS_OK);
	CHECK_EQ(gs_add_link(id, OSG_FD, DISP1_FD, pools, &tmpl, "d1", NULL), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, VPE_FD, MODE_FLOW_BY_TICK, 1, 0), GS_OK);
	CHECK_EQ(gs_set_entity_mode(id, VPE2_FD, MODE_FLOW_BY_TICK, 1, 0), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, DISP_FD, 25), GS_OK);
	CHECK_EQ(gs_set_reference_clock(id, DISP1_FD, 30), GS_OK);
	clock_ret = 0;
	CHECK_EQ(apply_one(id), GS_OK);
	c0 = clk_of(DISP_FD);
	c1 = clk_of(DISP1_FD);
	CHECK(c0 != NULL && c1 != NULL && c0 != c1);
	CHECK(gs_find_running_enode(VPE_FD)->clk == c0);
	CHECK(gs_find_running_enode(VPE2_FD)->clk == c1);
	complete_all();
}

static void test_onsite(void)
{
	BUFFER_POOL_HDL pools[4] = { 0 };
	struct video_entity_job_t *o, *e;
	GRAPH_HDL g;
	int ms, id;

	/* capture -> [c] -> osg (works in place) -> [c] -> encoder */
	reset_world();
	pools[0] = make_pool("p", POOL_FIXED_SIZE, &ms);
	g = gs_create_graph(on_notify, NULL, "osg");
	id = gs_new_graph_version(g, 1);
	init_tmpl();
	CHECK_EQ(gs_add_link(id, CAP_FD, OSG_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK_EQ(gs_add_link(id, OSG_FD, ENC_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK(gs_find_enode(gs_ver_by_id(id), OSG_FD)->flags & EN_ONSITE);
	CHECK_EQ(apply_one(id), GS_OK);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(ENC_FD), 0);		/* the encoder waits for the osg */
	o = find_job(OSG_FD);
	CHECK(o != NULL);
	CHECK_EQ(o->out_buf.buf[0].addr_pa, o->in_buf.buf[0].addr_pa);
	complete(o, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	CHECK(e != NULL);
	CHECK_EQ(count_jobs(OSG_FD), 0);		/* the osg does not take its own output */
	complete(e, JOB_STATUS_FINISH);
	CHECK_EQ(bufs_used(ms), GS_DEF_BUF_COUNT - 1 + 1);
	complete_all();
	CHECK_EQ(ms_free_errors, 0);

	/*
	 * the osg's copy is the same buffer: it does not count against the
	 * node's buffers (the 64-bit NBD App's display input, 3 buffers with
	 * an osg on it, showed at most 2 frames at a time)
	 */
	reset_world();
	pools[0] = make_pool("p", POOL_FIXED_SIZE, &ms);
	g = gs_create_graph(on_notify, NULL, "osg");
	id = gs_new_graph_version(g, 1);
	CHECK_EQ(gs_add_link(id, CAP_FD, OSG_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK_EQ(gs_add_link(id, OSG_FD, ENC_FD, pools, &tmpl, "c", NULL), GS_OK);
	CHECK_EQ(apply_one(id), GS_OK);
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	complete_fd(OSG_FD, JOB_STATUS_FINISH);
	e = find_job(ENC_FD);
	CHECK(e != NULL);
	complete_fd(CAP_FD, JOB_STATUS_FINISH);
	complete_fd(OSG_FD, JOB_STATUS_FINISH);
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT - 2);
	complete(e, JOB_STATUS_FINISH);		/* one buffer free: the capture gets it */
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT - 1);
	CHECK_EQ(bufs_used(ms), GS_DEF_BUF_COUNT);
	complete_all();
	CHECK_EQ(ms_free_errors, 0);
}

static void test_putjob_fail_and_reset(void)
{
	unsigned int en = 0;
	GRAPH_HDL g;
	int ms, id;

	reset_world();
	id = build_cap_enc(&g, &ms, 1);
	putjob_fail_next = 100;
	CHECK_EQ(apply_one(id), GS_OK);
	/* refused jobs complete as failed; the node waits for the service tick */
	CHECK_EQ(count_jobs(CAP_FD), 0);
	CHECK_EQ(bufs_used(ms), 0);
	CHECK(gs_find_running_enode(CAP_FD)->pj_error);
	CHECK_EQ(gs.putjob_fail, GS_DEF_BUF_COUNT);
	putjob_fail_next = 0;
	gs_service();
	CHECK_EQ(count_jobs(CAP_FD), GS_DEF_BUF_COUNT);
	nstops = 0;
	CHECK_EQ(sch_reset_entity(CAP_FD, 1), 0);
	CHECK_EQ(nstops, 2);
	CHECK_EQ(sch_reset_entity(BAD_FD, 0), -1);
	CHECK_EQ(sch_set_no_call_em_stop(ENC_FD, (en = 1, &en)), 0);
	nstops = 0;
	CHECK_EQ(sch_reset_entity(CAP_FD, 1), 0);
	CHECK_EQ(nstops, 1);
	CHECK_EQ(sch_get_no_call_em_stop(BAD_FD, &en), -1);
	complete_all();
}

static char outbuf[16384];
static size_t outlen;

static void out_put(struct gs_out *o, const char *s)
{
	size_t n = strlen(s);

	(void)o;
	if (outlen + n < sizeof(outbuf)) {
		memcpy(outbuf + outlen, s, n + 1);
		outlen += n;
	}
}

static void test_show(void)
{
	struct gs_out o = { out_put, NULL };
	GRAPH_HDL g;
	int ms, id;

	reset_world();
	id = build_cap_enc(&g, &ms, 1);
	CHECK_EQ(apply_one(id), GS_OK);
	outlen = 0;
	gs_show_graph(&o, MODE_PERF);
	CHECK(strstr(outbuf, "graph ce") != NULL);
	CHECK(strstr(outbuf, "[cap0]") != NULL);
	CHECK(strstr(outbuf, "vcap fd 10000001") != NULL);
	outlen = 0;
	gs_show_graph(&o, GRAPH_INFO_POOL_MODE);
	CHECK(strstr(outbuf, "pool cap_pool fixed") != NULL);
	outlen = 0;
	gs_show_sch(&o);
	CHECK(strstr(outbuf, "job ") != NULL);
	outlen = 0;
	gs_show_left_frames(&o, "h26x");
	CHECK(strstr(outbuf, "left_frames(4)") != NULL);
	complete_all();
}

int main(int argc, char **argv)
{
	verbose = argc > 1 && !strcmp(argv[1], "-v");
	alarm(30);				/* a scheduling loop must not hang the build */
	gs_core_init();
	test_build();
	test_layouts();
	test_flow();
	test_ratio_count();
	test_exhaust();
	test_graph_scope();
	test_reserve();
	test_varlen();
	test_varlen_fragments();
	test_datain();
	test_switch();
	test_timeout();
	test_tick();
	test_tick_keep();
	test_group_modes();
	test_group_frame();
	test_tick_waits();
	test_one_of_n_windows();
	test_two_displays();
	test_onsite();
	test_putjob_fail_and_reset();
	test_keep_frame();
	test_show();
	CHECK_EQ(module_refs, (int)gs.jobs_live);
	gs_core_exit();
	CHECK_EQ(live_allocs, 0);
	CHECK_EQ(lock_errors, 0);
	TEST_DONE();
}
