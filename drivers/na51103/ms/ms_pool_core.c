// SPDX-License-Identifier: GPL-2.0
/*
 * open_ms buffer pools: the allocator (see ms_pool.h). Builds in the
 * kernel (ms_pool.c holds the lock) and on the host (tests/ms_pool_test.c).
 *
 * Every pool keeps the buffers in use in one list sorted by address.
 * A fixed layout lays sub-pools of equal buffers from the start of the
 * pool; a buffer of a layout can be handed out when no buffer in use
 * overlaps it (one of an older layout may still sit there). Space above
 * the layouts serves out-of-layout buffers, carved from the top down.
 */
#include "ms_pool.h"

static void buf_link(struct msp_pool *p, struct msp_buf *b)
{
	struct msp_link *pos;

	for (pos = p->used.next; pos != &p->used; pos = pos->next)
		if (msp_entry(pos, struct msp_buf, used)->begin > b->begin)
			break;
	msp_list_add_before(&b->used, pos);
}

static int range_hits(unsigned int b0, unsigned int e0, unsigned int b1, unsigned int e1)
{
	return b0 <= e1 && b1 <= e0;
}

/* a buffer in use overlaps [begin, end] */
static int overlaps(struct msp_pool *p, unsigned int begin, unsigned int end)
{
	struct msp_link *l;

	for (l = p->used.next; l != &p->used; l = l->next) {
		struct msp_buf *b = msp_entry(l, struct msp_buf, used);

		if (range_hits(b->begin, b->end, begin, end))
			return 1;
		if (b->end2 && range_hits(b->begin2, b->end2, begin, end))
			return 1;
	}
	return 0;
}

static unsigned int pool_end(const struct msp_pool *p)
{
	return p->pa + p->size - 1;
}

/*
 * The highest MSP_ALIGN-aligned [begin, begin + size) in [lo, pool end]
 * that no buffer in use overlaps; 0 if there is none.
 */
static unsigned int find_gap_top(struct msp_pool *p, unsigned int lo, unsigned int size)
{
	unsigned long long top = (unsigned long long)p->pa + p->size;	/* exclusive */
	struct msp_link *l;

	if (!size || size > p->size)
		return 0;
	lo = msp_align(lo, MSP_ALIGN);
	for (l = p->used.prev;; l = l->prev) {
		unsigned long long gap_lo = lo;
		struct msp_buf *b = l != &p->used ? msp_entry(l, struct msp_buf, used) : NULL;

		if (b && (unsigned long long)b->end + 1 > gap_lo)
			gap_lo = (unsigned long long)b->end + 1;
		if (top > gap_lo && top - gap_lo >= size) {
			unsigned int cand = (unsigned int)(top - size) & ~(MSP_ALIGN - 1);

			if (cand >= gap_lo && !overlaps(p, cand, cand + size - 1))
				return cand;
		}
		if (!b)
			return 0;
		if (b->begin < top)
			top = b->begin;
		if (top <= lo)
			return 0;
	}
}

static void ddr_init(struct msp_ddr *d)
{
	memset(d, 0, sizeof(*d));
	msp_list_init(&d->pools);
	msp_list_init(&d->user_bufs);
}

void msp_mgr_init(struct msp_mgr *m)
{
	int i;

	memset(m, 0, sizeof(*m));
	for (i = 0; i < MSP_MAX_DDR; i++)
		ddr_init(&m->ddr[i]);
	msp_list_init(&m->orphans);
	msp_list_init(&m->vorphans);
	msp_list_init(&m->detached);
}

/* ---- layouts ---- */

static void flayout_put(struct msp_pool *p, struct msp_flayout *l)
{
	int i;

	if (!l)
		return;
	if (l->busy) {
		msp_list_add_before(&l->link, &p->retired);
		return;
	}
	for (i = 0; i < l->nsub; i++)
		MSP_FREE(l->sub[i].bufs);
	MSP_FREE(l);
}

static void vlayout_put(struct msp_pool *p, struct msp_vlayout *l)
{
	if (!l)
		return;
	if (l->busy) {
		msp_list_add_before(&l->link, &p->retired);
		return;
	}
	MSP_FREE(l);
}

/* a buffer of a replaced layout went back: free the layout once unused */
static void layout_unbusy(struct msp_pool *p, struct msp_flayout *fl, struct msp_vlayout *vl)
{
	if (fl) {
		if (--fl->busy == 0 && fl != p->cur && fl != p->old) {
			msp_list_del(&fl->link);
			flayout_put(p, fl);
		}
	} else if (vl) {
		if (--vl->busy == 0 && vl != p->vcur && vl != p->vold) {
			msp_list_del(&vl->link);
			vlayout_put(p, vl);
		}
	}
}

/* ---- pools ---- */

static int pool_in_list(struct msp_mgr *m, struct msp_pool *p)
{
	int i;
	struct msp_link *l;

	for (i = 0; i < MSP_MAX_DDR; i++)
		for (l = m->ddr[i].pools.next; l != &m->ddr[i].pools; l = l->next)
			if (msp_entry(l, struct msp_pool, node) == p)
				return 1;
	return 0;
}

int msp_pool_valid(struct msp_mgr *m, struct msp_pool *p)
{
	return p && pool_in_list(m, p);
}

static int range_free(struct msp_mgr *m, int ddr, unsigned int pa, unsigned int size)
{
	struct msp_link *l;

	for (l = m->ddr[ddr].pools.next; l != &m->ddr[ddr].pools; l = l->next) {
		struct msp_pool *q = msp_entry(l, struct msp_pool, node);

		if (range_hits(q->pa, pool_end(q), pa, pa + size - 1))
			return 0;
	}
	return 1;
}

static struct msp_pool *pool_new(struct msp_mgr *m, const ms_pool_attribute_t *a, int type,
				 unsigned int pa, unsigned int size, int flag)
{
	struct msp_pool *p = MSP_ZALLOC(sizeof(*p));

	if (!p)
		return NULL;
	p->mgr = m;
	strncpy(p->name, a->name ? a->name : "", MSP_NAME_LEN - 1);
	p->type = type;
	p->ddr = a->ddr_no;
	p->pa = pa;
	p->size = size;
	p->flags = flag;
	p->can_from_old = 1;
	p->enc_out = !strncmp(p->name, "enc_out_ddr", 11);
	p->layout_end = pa;
	p->last_layout_end = pa;
	p->max_buf_end = pa;
	msp_list_init(&p->used);
	msp_list_init(&p->retired);
	msp_list_init(&p->waiters);
	msp_list_init(&p->node);
	return p;
}

/* a layout of a pool going away: kept (orphaned) while buffers of it are held */
static void layout_orphan(struct msp_mgr *m, struct msp_flayout *fl, struct msp_vlayout *vl)
{
	if (fl) {
		if (fl->busy)
			msp_list_add_before(&fl->link, &m->orphans);
		else
			flayout_put(NULL, fl);
	} else if (vl) {
		if (vl->busy)
			msp_list_add_before(&vl->link, &m->vorphans);
		else
			vlayout_put(NULL, vl);
	}
}

/*
 * The vendor frees a pool even with buffers in use, leaving their
 * holders with dangling handles. Here such buffers are detached instead
 * (pool NULL): each keeps the pool's mapping (map_get) until it is freed,
 * the release paths find it by address (msp_detached_by_pa), and freeing
 * it then only releases its memory.
 */
static void pool_free(struct msp_mgr *m, struct msp_pool *p)
{
	struct msp_link *l;

	while (!msp_list_empty(&p->waiters)) {
		struct msp_waiter *w = msp_entry(p->waiters.next, struct msp_waiter, link);

		if (w->twin) {
			msp_list_del(&w->twin->link);
			MSP_FREE(w->twin);
		}
		msp_list_del(&w->link);
		MSP_FREE(w);
	}
	while (!msp_list_empty(&p->used)) {
		struct msp_buf *b = msp_entry(p->used.next, struct msp_buf, used);

		msp_list_del(&b->used);
		msp_list_add_before(&b->used, &m->detached);
		b->map = m->map_get ? m->map_get(p) : NULL;
		b->pool = NULL;
	}
	while (!msp_list_empty(&p->retired)) {
		l = p->retired.next;
		msp_list_del(l);
		if (p->type == MS_FIXED_BUF)
			layout_orphan(m, msp_entry(l, struct msp_flayout, link), NULL);
		else
			layout_orphan(m, NULL, msp_entry(l, struct msp_vlayout, link));
	}
	layout_orphan(m, p->cur, NULL);
	layout_orphan(m, p->old, NULL);
	layout_orphan(m, NULL, p->vcur);
	layout_orphan(m, NULL, p->vold);
	if (m->ddr[p->ddr].spare == p)
		m->ddr[p->ddr].spare = NULL;
	if (m->unmap)
		m->unmap(p);
	MSP_FREE(p);
}

int msp_pool_create(struct msp_mgr *m, struct msp_pool **out, int n,
		    const ms_pool_attribute_t *attr, const int *flags, unsigned int start_pa)
{
	struct msp_pool *fixed = NULL, *var = NULL;
	unsigned int total = 0;
	int i, ddr;

	if (n <= 0 || !attr || !out)
		return -1;
	ddr = attr[0].ddr_no;
	if (ddr < 0 || ddr >= MSP_MAX_DDR)
		return -1;
	for (i = 0; i < n; i++) {
		if (attr[i].ddr_no != ddr)
			return -1;	/* "hybrid pool must in same ddr ch" */
		if (attr[i].type != MS_FIXED_BUF && attr[i].type != MS_VARLEN_BUF)
			return -1;
		if (attr[i].size > 0xffffffffu - total)
			return -1;	/* the sizes wrap */
		total += attr[i].size;
	}
	if (!total || start_pa + total - 1 < start_pa || !range_free(m, ddr, start_pa, total))
		return -1;
	for (i = 0; i < n; i++) {
		struct msp_pool **pp = attr[i].type == MS_FIXED_BUF ? &fixed : &var;
		struct msp_pool *p = *pp;

		if (!p) {
			p = pool_new(m, &attr[i], attr[i].type, start_pa, total, flags ? flags[i] : 0);
			if (!p)
				goto fail;
			if (m->map) {
				p->va = m->map(p);
				if (!p->va) {
					MSP_FREE(p);
					goto fail;
				}
			}
			*pp = p;
		}
		if (p->nnames < MSP_NAMES)
			strncpy(p->names[p->nnames++], attr[i].name ? attr[i].name : "",
				MSP_NAME_LEN - 1);
		out[i] = p;
	}
	for (i = 0; i < 2; i++) {
		struct msp_pool *p = i ? var : fixed;

		if (!p)
			continue;
		msp_list_add_before(&p->node, &m->ddr[ddr].pools);
		/* the first pool named "common" of a DDR is its spare pool */
		if (!m->ddr[ddr].spare && !strncmp(p->name, "common", 6))
			m->ddr[ddr].spare = p;
	}
	m->ddr[ddr].used_bytes += total;
	return 0;
fail:
	for (i = 0; i < 2; i++) {
		struct msp_pool *p = i ? var : fixed;

		if (p) {
			if (m->unmap)
				m->unmap(p);
			MSP_FREE(p);
		}
	}
	for (i = 0; i < n; i++)
		out[i] = NULL;
	return -1;
}

int msp_pool_destroy(struct msp_mgr *m, struct msp_pool *p)
{
	if (!msp_pool_valid(m, p))
		return -1;
	msp_list_del(&p->node);
	if (m->ddr[p->ddr].used_bytes >= p->size)
		m->ddr[p->ddr].used_bytes -= p->size;
	pool_free(m, p);
	return 0;
}

void msp_mgr_release(struct msp_mgr *m)
{
	int i;

	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_ddr *d = &m->ddr[i];

		while (!msp_list_empty(&d->pools)) {
			struct msp_pool *p = msp_entry(d->pools.next, struct msp_pool, node);

			msp_list_del(&p->node);
			pool_free(m, p);
		}
	}
	/* buffers still held are forgotten: their layouts and headers go */
	while (!msp_list_empty(&m->detached)) {
		struct msp_buf *b = msp_entry(m->detached.next, struct msp_buf, used);

		msp_list_del(&b->used);
		if (b->user_buf)
			msp_list_del(&b->ulink);
		if (b->map && m->map_put)
			m->map_put(b->map);
		b->map = NULL;
		if (!b->flayout)
			MSP_FREE(b);
	}
	while (!msp_list_empty(&m->orphans)) {
		struct msp_flayout *fl = msp_entry(m->orphans.next, struct msp_flayout, link);

		msp_list_del(&fl->link);
		fl->busy = 0;
		flayout_put(NULL, fl);
	}
	while (!msp_list_empty(&m->vorphans)) {
		struct msp_vlayout *vl = msp_entry(m->vorphans.next, struct msp_vlayout, link);

		msp_list_del(&vl->link);
		vl->busy = 0;
		vlayout_put(NULL, vl);
	}
	for (i = 0; i < MSP_MAX_DDR; i++)
		ddr_init(&m->ddr[i]);
}

static int name_is(const struct msp_pool *p, const char *name)
{
	int i;

	if (!strncmp(p->name, name, MSP_NAME_LEN))
		return 1;
	for (i = 0; i < p->nnames; i++)
		if (!strncmp(p->names[i], name, MSP_NAME_LEN))
			return 1;
	return 0;
}

struct msp_pool *msp_pool_by_name(struct msp_mgr *m, const char *name, int ddr)
{
	struct msp_link *l;

	if (!name || ddr < 0 || ddr >= MSP_MAX_DDR)
		return NULL;
	for (l = m->ddr[ddr].pools.next; l != &m->ddr[ddr].pools; l = l->next) {
		struct msp_pool *p = msp_entry(l, struct msp_pool, node);

		if (name_is(p, name))
			return p;
	}
	return NULL;
}

struct msp_pool *msp_pool_by_pa(struct msp_mgr *m, unsigned int pa, int ddr)
{
	struct msp_link *l;

	if (ddr < 0 || ddr >= MSP_MAX_DDR)
		return NULL;
	for (l = m->ddr[ddr].pools.next; l != &m->ddr[ddr].pools; l = l->next) {
		struct msp_pool *p = msp_entry(l, struct msp_pool, node);

		if (pa >= p->pa && pa <= pool_end(p))
			return p;
	}
	return NULL;
}

/*
 * gs reports the version it runs: once it has caught up with the layout
 * (ver + 1 >= gs_ver), the pool stops borrowing from the spare pool,
 * unless the pool was configured to always do so.
 */
void msp_notify_from_gs(struct msp_pool *p, int ver)
{
	if (!p || (p->type != MS_FIXED_BUF && p->type != MS_VARLEN_BUF))
		return;
	if (ver + 1 >= p->gs_ver && !(p->flags & MSP_FLAG_CANFROM_FREE_POOL))
		p->can_from_spare = 0;
}

/* ---- fixed layouts ---- */

static int des_cmp_sort(ms_fixed_buf_des_t *d, int n)
{
	int i, j;

	/* insertion sort by size, then merge equal sizes */
	for (i = 1; i < n; i++) {
		ms_fixed_buf_des_t t = d[i];

		for (j = i; j > 0 && d[j - 1].size > t.size; j--)
			d[j] = d[j - 1];
		d[j] = t;
	}
	for (i = 0, j = 0; i < n; i++) {
		if (j && d[j - 1].size == d[i].size) {
			d[j - 1].nr += d[i].nr;
			continue;
		}
		d[j++] = d[i];
	}
	return j;
}

static unsigned long long des_total(const ms_fixed_buf_des_t *d, int n)
{
	unsigned long long t = 0;
	int i;

	for (i = 0; i < n; i++)
		t += (unsigned long long)d[i].size * d[i].nr;
	return t;
}

/* place the sub-pools from start; the end of the last buffer, or 0 if past limit */
static unsigned int place(const ms_fixed_buf_des_t *d, int n, unsigned int start,
			  unsigned int limit)
{
	unsigned long long a = start;
	int i;
	unsigned int k;

	for (i = 0; i < n; i++)
		for (k = 0; k < d[i].nr; k++) {
			a = msp_align((unsigned int)a, MSP_ALIGN) + (unsigned long long)d[i].size;
			if (a - 1 > limit)
				return 0;
		}
	return (unsigned int)(a - 1);
}

int msp_fixed_layout(struct msp_pool *p, const ms_fixed_buf_des_t *des, int ver, int user)
{
	ms_fixed_buf_des_t d[MSP_MAX_SUBPOOL];
	struct msp_flayout *l;
	unsigned long long total;
	unsigned int start, addr, end;
	int n = 0, i, ret = 0;
	unsigned int k;

	if (!p || p->type != MS_FIXED_BUF || !des)
		return -1;
	if (p->by_user && !user)
		return 0;	/* the user owns the layout: gs's is ignored */
	while (des[n].size && des[n].nr) {
		if (n == MSP_MAX_SUBPOOL)
			return -1;
		d[n] = des[n];
		n++;
	}
	n = des_cmp_sort(d, n);
	p->gs_ver = ver;
	start = p->pa + p->layout_start;
	total = des_total(d, n);
	if (total > p->size - p->layout_start) {
		/* the vendor's reduction: scale every count down, at least one each */
		unsigned long long unit = MSP_DIV64(total, 100);
		unsigned int ratio = unit ? (unsigned int)MSP_DIV64(p->size - p->layout_start, unit) : 0;

		for (i = 0; i < n; i++) {
			d[i].nr = (unsigned int)MSP_DIV64((unsigned long long)ratio * d[i].nr, 100);
			if (!d[i].nr)
				d[i].nr = 1;
		}
		if (des_total(d, n) > p->size - p->layout_start)
			return -1;
		ret = 1;
	}
	end = n ? place(d, n, start, pool_end(p)) : start;
	if (n && !end)
		return -1;	/* alignment padding pushed it past the pool */
	l = MSP_ZALLOC(sizeof(*l));
	if (!l)
		return -1;
	msp_list_init(&l->link);
	addr = start;
	for (i = 0; i < n; i++) {
		struct msp_subpool *s = &l->sub[i];

		s->e_size = d[i].size;
		s->nr = d[i].nr;
		s->range = d[i].range;
		s->base = addr;
		s->bufs = MSP_ZALLOC(sizeof(struct msp_buf) * s->nr);
		if (!s->bufs) {
			l->nsub = i;
			flayout_put(p, l);
			return -1;
		}
		for (k = 0; k < s->nr; k++) {
			struct msp_buf *b = &s->bufs[k];

			b->magic = MSP_FREED_MAGIC;
			b->pool = p;
			b->begin = addr;
			b->pa = msp_align(addr, MSP_ALIGN);
			b->size = s->e_size;
			b->end = b->pa + s->e_size - 1;
			b->va = p->va ? p->va + (b->pa - p->pa) : 0;
			b->ddr = p->ddr;
			b->flayout = l;
			b->sub = i;
			b->slot = -1;
			b->alloc_time = k;	/* order of use: the longest free first */
			msp_list_init(&b->used);
			msp_list_init(&b->ulink);
			addr = b->end + 1;
		}
		s->end = addr - 1;
		l->size += addr - s->base;
	}
	l->nsub = n;
	p->change_ver++;
	l->ver = p->change_ver;
	for (i = 0; i < n; i++)
		for (k = 0; k < l->sub[i].nr; k++)
			l->sub[i].bufs[k].layout_ver = l->ver;
	if (p->old) {
		struct msp_flayout *o = p->old;

		p->old = NULL;
		flayout_put(p, o);
	}
	p->old = p->cur;
	p->cur = l;
	if (!(p->flags & MSP_FLAG_FORBID_FREE_POOL) && (p->by_user || p->gs_ver > 1))
		p->can_from_spare = 1;
	end = start + l->size;	/* first byte after the layout */
	p->layout_end = p->last_layout_end > end ? p->last_layout_end : end;
	p->last_layout_end = end;
	if (end > p->max_buf_end)
		p->max_buf_end = end;
	p->can_from_old = 1;
	return ret;
}

int msp_fixed_layout_clear(struct msp_pool *p, const ms_fixed_buf_des_t *des, int ver, int user)
{
	static const ms_fixed_buf_des_t none[1];
	unsigned int end;
	int ret = -1;

	if (!p || p->type != MS_FIXED_BUF)
		return -1;
	if (!des)
		des = none;
	end = p->last_layout_end;
	if (!p->by_user || user) {
		ret = msp_fixed_layout(p, des, ver, user);
		if (ret >= 0)
			ret = msp_fixed_layout(p, des, ver, user);
		if (ret < 0)
			return -1;
		ret = 0;
	}
	/* the vendor resets these on success and on the by-user skip */
	p->layout_end = p->pa;
	p->last_layout_end = end;
	p->layout_start = 0;
	return ret;
}

/* ---- fixed buffers ---- */

static struct msp_subpool *sub_exact(struct msp_flayout *l, unsigned int size)
{
	int i;

	if (!l)
		return NULL;
	for (i = 0; i < l->nsub; i++)
		if (l->sub[i].e_size == size)
			return &l->sub[i];
	return NULL;
}

/* user layouts: a bigger buffer whose slack ("range") still covers size */
static struct msp_subpool *sub_fit(struct msp_flayout *l, unsigned int size)
{
	int i;

	if (!l)
		return NULL;
	for (i = 0; i < l->nsub; i++) {
		struct msp_subpool *s = &l->sub[i];

		if (s->e_size > size && s->e_size - s->range >= size)
			return s;
	}
	return NULL;
}

static struct msp_buf *sub_pick(struct msp_pool *owner, struct msp_subpool *s)
{
	struct msp_buf *best = NULL;
	unsigned int k;

	if (!s || s->nr_used >= s->nr)
		return NULL;
	for (k = 0; k < s->nr; k++) {
		struct msp_buf *b = &s->bufs[k];

		if (b->in_use || overlaps(owner, b->begin, b->end))
			continue;
		if (!best || (int)(b->alloc_time - best->alloc_time) < 0)
			best = b;
	}
	return best;
}

static void count_free(struct msp_subpool *s)
{
	unsigned int left;

	if (!s)
		return;
	left = s->nr - s->nr_used;
	s->free_count[left > 3 ? 3 : left]++;
}

static void buf_take(struct msp_pool *p, struct msp_buf *b, unsigned int magic, user_token_t user,
		     const char *name, unsigned int tag, unsigned int fd)
{
	b->magic = magic;
	b->in_use = 1;
	b->owner_tag = tag;
	b->free_tag = 0;
	b->alloc_tag = tag;
	b->alloc_counter = 1;
	b->alloc_fd = fd;
	b->reserve_fd = 0;
	b->user = user;
	memset(b->name, 0, sizeof(b->name));
	if (name)
		strncpy(b->name, name, MSP_NAME_LEN - 1);
	b->alloc_time = MSP_NOW();
	b->ddr = p->ddr;
	buf_link(p, b);
}

static struct msp_buf *alloc_in(struct msp_pool *p, struct msp_flayout *l, struct msp_subpool *s,
				user_token_t user, const char *name, unsigned int tag,
				unsigned int fd)
{
	struct msp_buf *b = sub_pick(p, s);

	if (!b)
		return NULL;
	buf_take(p, b, MSP_FIXED_MAGIC, user, name, tag, fd);
	b->out_layout = 0;
	b->user_buf = 0;
	s->nr_used++;
	l->busy++;
	return b;
}

/* out of layout: above the layouts (the whole pool for the spare pool) */
static struct msp_buf *alloc_out(struct msp_pool *p, unsigned int size, user_token_t user,
				 const char *name, unsigned int tag, unsigned int fd)
{
	unsigned int sz = msp_align(size, MSP_ALIGN), begin;
	struct msp_buf *b;

	begin = find_gap_top(p, p->layout_end, sz);
	if (!begin)
		return NULL;
	b = MSP_ZALLOC(sizeof(*b));
	if (!b)
		return NULL;
	msp_list_init(&b->used);
	msp_list_init(&b->ulink);
	b->pool = p;
	b->begin = begin;
	b->end = begin + sz - 1;
	b->pa = begin;
	b->size = size;
	b->va = p->va ? p->va + (begin - p->pa) : 0;
	b->slot = -1;
	b->layout_ver = p->cur ? p->cur->ver : 0;
	buf_take(p, b, p->type == MS_VARLEN_BUF ? MSP_VARLEN_MAGIC : MSP_FIXED_MAGIC, user, name,
		 tag, fd);
	b->out_layout = 1;
	if (b->end + 1 > p->max_buf_end)
		p->max_buf_end = b->end + 1;
	return b;
}

static struct msp_pool *spare_of(struct msp_pool *p)
{
	struct msp_pool *s = p->mgr ? p->mgr->ddr[p->ddr].spare : NULL;

	return s && s != p && s->type == MS_FIXED_BUF ? s : NULL;
}

static void account(struct msp_pool *p, struct msp_buf *b)
{
	if (b->pool == p) {
		p->used_bytes += b->size;
		if (p->used_bytes > p->max_used_bytes)
			p->max_used_bytes = p->used_bytes;
	} else {
		b->pool->used_bytes += b->size;
		if (b->pool->used_bytes > b->pool->max_used_bytes)
			b->pool->max_used_bytes = b->pool->used_bytes;
	}
}

struct msp_buf *msp_fixed_alloc(struct msp_pool *p, unsigned int size, user_token_t user,
				const char *name, unsigned int tag, unsigned int fd, int ver,
				int check_ver)
{
	struct msp_subpool *s = NULL;
	struct msp_buf *b = NULL;

	if (!p || p->type != MS_FIXED_BUF || !size)
		return NULL;
	if (p->by_user) {
		s = sub_exact(p->cur, size);
		if (s)
			b = alloc_in(p, p->cur, s, user, name, tag, fd);
		if (!b) {
			struct msp_subpool *f = sub_fit(p->cur, size);

			if (f) {
				s = f;
				b = alloc_in(p, p->cur, f, user, name, tag, fd);
			}
		}
	} else {
		s = sub_exact(p->cur, size);
		if (s)
			b = alloc_in(p, p->cur, s, user, name, tag, fd);
		if (!b)
			b = alloc_out(p, size, user, name, tag, fd);
	}
	if (!b && p->can_from_spare) {
		struct msp_pool *sp = spare_of(p);

		if (sp)
			b = alloc_out(sp, size, user, name, tag, fd);
	}
	if (!b && check_ver && p->gs_ver != ver && p->old)
		b = alloc_in(p, p->old, sub_exact(p->old, size), user, name, tag, fd);
	count_free(s);
	if (s)
		p->count_sampled = 1;
	if (b)
		account(p, b);
	else
		p->alloc_fail++;
	return b;
}

/* would msp_fixed_alloc() succeed now (waiters) */
static int can_alloc(struct msp_pool *p, unsigned int size, int allow_old)
{
	struct msp_pool *sp;

	if (!p || p->type != MS_FIXED_BUF)
		return 0;
	if (sub_pick(p, sub_exact(p->cur, size)))
		return 1;
	if (p->by_user && sub_pick(p, sub_fit(p->cur, size)))
		return 1;
	if (allow_old && p->can_from_old && sub_pick(p, sub_exact(p->old, size)))
		return 1;
	if (!p->by_user && find_gap_top(p, p->layout_end, msp_align(size, MSP_ALIGN)))
		return 1;
	sp = p->can_from_spare ? spare_of(p) : NULL;
	return sp && find_gap_top(sp, sp->layout_end, msp_align(size, MSP_ALIGN));
}

static int is_buf(const struct msp_buf *b)
{
	return b && (b->magic == MSP_FIXED_MAGIC || b->magic == MSP_VARLEN_MAGIC ||
		     b->magic == MSP_FREED_MAGIC);
}

int msp_buf_valid(struct msp_mgr *m, const struct msp_buf *b)
{
	(void)m;
	return is_buf(b);
}

/* a variable buffer freed before completion: completed with one page */
static void implicit_complete(struct msp_buf *b)
{
	unsigned int sz[2] = { MSP_PAGE, 0 };

	if (b->end - b->begin + 1 < MSP_PAGE)
		sz[0] = b->end - b->begin + 1;
	if (b->pool)
		msp_varlen_complete(b->pool, b->slot_id, b, sz);
	b->need_complete = 0;
}

/* a buffer of a destroyed pool: its layout lives on the orphan list */
static void orphan_put(struct msp_mgr *m, struct msp_buf *b)
{
	msp_list_del(&b->used);
	if (b->map && m->map_put)
		m->map_put(b->map);
	b->map = NULL;
	b->in_use = 0;
	b->magic = MSP_FREED_MAGIC;
	if (b->user_buf) {
		msp_list_del(&b->ulink);
		m->ddr[b->ddr].user_cnt--;
	}
	if (b->flayout) {
		if (--b->flayout->busy == 0) {
			msp_list_del(&b->flayout->link);
			flayout_put(NULL, b->flayout);
		}
		return;
	}
	if (b->vlayout && --b->vlayout->busy == 0) {
		msp_list_del(&b->vlayout->link);
		vlayout_put(NULL, b->vlayout);
	}
	MSP_FREE(b);
}

/* the last reference went: back to the layout or the free space */
static void buf_put(struct msp_mgr *m, struct msp_buf *b)
{
	struct msp_pool *p = b->pool;

	if (!p) {
		orphan_put(m, b);
		return;
	}
	if (b->magic == MSP_VARLEN_MAGIC && b->need_complete)
		implicit_complete(b);
	msp_list_del(&b->used);
	if (b->user_buf) {
		msp_list_del(&b->ulink);
		m->ddr[p->ddr].user_cnt--;
		b->user_buf = 0;
	}
	p->used_bytes = p->used_bytes >= b->size + b->size2 ? p->used_bytes - b->size - b->size2 : 0;
	b->in_use = 0;
	b->owner_tag = 0;
	b->alloc_counter = 0;
	if (b->flayout) {
		struct msp_flayout *l = b->flayout;

		b->magic = MSP_FREED_MAGIC;
		l->sub[b->sub].nr_used--;
		b->alloc_time = MSP_NOW();
		layout_unbusy(p, l, NULL);
		return;
	}
	if (b->vlayout) {
		struct msp_vlayout *l = b->vlayout;
		struct msp_slot *s = &l->slot[b->slot];

		s->need_complete = 0;
		if (--s->used_counter <= 0) {
			/* slot empty: the ring starts over */
			s->used_counter = 0;
			s->ubegin = s->uend = s->begin;
			s->usize = 0;
			s->bytes = 0;
		}
		b->magic = 0;
		layout_unbusy(p, NULL, l);
		MSP_FREE(b);
		return;
	}
	b->magic = 0;
	MSP_FREE(b);
}

int msp_buf_free(struct msp_mgr *m, struct msp_buf *b, unsigned int tag, int *freed)
{
	if (freed)
		*freed = 0;
	if (!is_buf(b))
		return -1;
	if (b->magic == MSP_FREED_MAGIC || !b->in_use)
		return -2;
	/* MS_JPG may drop a buffer it does not hold (the vendor's exception) */
	if (b->magic == MSP_FIXED_MAGIC && tag != MS_JPG && !(b->owner_tag & tag))
		return -1;
	if (b->magic == MSP_VARLEN_MAGIC && !(b->owner_tag & tag))
		return -1;
	if (b->alloc_counter <= 0)
		return -1;
	b->owner_tag &= ~tag;
	b->free_tag |= tag;
	if (--b->alloc_counter > 0)
		return 0;
	buf_put(m, b);
	if (freed)
		*freed = 1;
	return 0;
}

struct msp_pool *msp_fixed_pool_by_pa(struct msp_mgr *m, unsigned int pa, int ddr)
{
	struct msp_link *l;

	if (ddr < 0 || ddr >= MSP_MAX_DDR)
		return NULL;
	for (l = m->ddr[ddr].pools.next; l != &m->ddr[ddr].pools; l = l->next) {
		struct msp_pool *p = msp_entry(l, struct msp_pool, node);

		if (p->type == MS_FIXED_BUF && pa >= p->pa && pa <= pool_end(p))
			return p;
	}
	return NULL;
}

static struct msp_buf *buf_in(struct msp_pool *p, unsigned int pa)
{
	struct msp_link *l;

	for (l = p->used.next; l != &p->used; l = l->next) {
		struct msp_buf *b = msp_entry(l, struct msp_buf, used);

		if (b->alloc_counter > 0 && pa >= b->pa && pa - b->pa < b->size)
			return b;
	}
	return NULL;
}

/* a held buffer of a destroyed pool (magic: MSP_FIXED_MAGIC or MSP_VARLEN_MAGIC) */
struct msp_buf *msp_detached_by_pa(struct msp_mgr *m, unsigned int pa, int ddr,
				   unsigned int magic)
{
	struct msp_link *l;

	for (l = m->detached.next; l != &m->detached; l = l->next) {
		struct msp_buf *b = msp_entry(l, struct msp_buf, used);

		if (b->magic != magic || b->alloc_counter <= 0 || (ddr >= 0 && b->ddr != ddr))
			continue;
		if (magic == MSP_VARLEN_MAGIC ? b->pa == pa : pa >= b->pa && pa - b->pa < b->size)
			return b;
	}
	return NULL;
}

struct msp_buf *msp_buf_by_pa(struct msp_mgr *m, unsigned int pa, int ddr)
{
	struct msp_pool *p = msp_fixed_pool_by_pa(m, pa, ddr);
	struct msp_buf *b = p ? buf_in(p, pa) : NULL;

	return b ? b : msp_detached_by_pa(m, pa, ddr, MSP_FIXED_MAGIC);
}

#define PATH_MASK	0xFF000000u
#define FD_PUSH_IN	0xFEFEFEF0u
#define FD_PUSH_OUT	0xFEFEFEF1u	/* the buffer is a job's output */
#define TAG_PUSH_IN	0x2u		/* owner bits set by the push fds (MS_JPG / MS_PUSH) */
#define TAG_PUSH_OUT	0x8u
#define TAG_DRIVERS	0x80u		/* MS_EM and above: entity drivers */

int msp_reserve(struct msp_mgr *m, unsigned int pa, unsigned int tag, int ddr, unsigned int fd)
{
	struct msp_pool *p = msp_fixed_pool_by_pa(m, pa, ddr);
	struct msp_buf *b;

	if (!p || !pa || !tag || ddr < 0 || ddr >= MSP_MAX_DDR)
		return -1;
	b = buf_in(p, pa);
	if (!b)
		return -5;
	if (!(tag & PATH_MASK)) {
		if (b->owner_tag & tag)
			return -1;	/* reserved by this caller already */
	} else if (fd == FD_PUSH_OUT &&
		   ((b->owner_tag & (TAG_PUSH_IN | TAG_PUSH_OUT)) || b->owner_tag >= TAG_DRIVERS)) {
		return -1;	/* held as a trigger buffer or by a driver: not an output */
	}
	if (b->magic != MSP_FIXED_MAGIC)
		return -2;
	b->alloc_counter++;
	if (!(tag & PATH_MASK)) {
		b->owner_tag |= tag;
		b->free_tag &= ~tag;
	} else {
		b->path = tag;
		if (fd == FD_PUSH_OUT) {
			b->owner_tag |= TAG_PUSH_OUT;
			b->free_tag &= ~TAG_PUSH_OUT;
		} else if (fd == FD_PUSH_IN) {
			b->owner_tag |= TAG_PUSH_IN;
			b->free_tag &= ~TAG_PUSH_IN;
		}
	}
	if (!b->alloc_fd && fd != FD_PUSH_IN && fd != FD_PUSH_OUT)
		b->alloc_fd = fd;
	b->reserve_fd = fd;
	return b->alloc_counter;
}

int msp_release(struct msp_mgr *m, unsigned int pa, unsigned int tag, int ddr, int *freed,
		struct msp_pool **pool)
{
	struct msp_pool *p = msp_fixed_pool_by_pa(m, pa, ddr);
	struct msp_buf *b;

	if (freed)
		*freed = 0;
	b = p ? buf_in(p, pa) : NULL;
	if (!b)
		b = msp_detached_by_pa(m, pa, ddr, MSP_FIXED_MAGIC);
	if (!b)
		return p ? -5 : -1;
	if (pool)
		*pool = b->pool;
	return msp_buf_free(m, b, tag, freed);
}

/* ---- queries ---- */

static unsigned int sub_free_nr(struct msp_pool *p, struct msp_subpool *s)
{
	unsigned int k, n = 0;

	if (!s)
		return 0;
	for (k = 0; k < s->nr; k++)
		if (!s->bufs[k].in_use && !overlaps(p, s->bufs[k].begin, s->bufs[k].end))
			n++;
	return n;
}

/* free buffers of size: the current layout, else the old one */
static unsigned int nr_flow(struct msp_pool *p, unsigned int size)
{
	struct msp_subpool *c = sub_exact(p->cur, size), *o = sub_exact(p->old, size);
	unsigned int n;

	if (!c && p->by_user)
		c = sub_fit(p->cur, size);
	if (c) {
		n = sub_free_nr(p, c);
		if (n || !o || !p->can_from_old)
			return n;
	}
	return o && p->can_from_old ? sub_free_nr(p, o) : 0;
}

/* the spare pool could serve size (and size2 too when pool2 may borrow) */
static int spare_serves(struct msp_pool *p, unsigned int size, struct msp_pool *p2,
			unsigned int size2)
{
	struct msp_pool *sp = p->can_from_spare ? spare_of(p) : NULL;

	if (!sp)
		return 0;
	if (size && !find_gap_top(sp, sp->layout_end, msp_align(size, MSP_ALIGN)))
		return 0;
	if (p2 && size2 && p2->can_from_spare && p2->ddr == p->ddr &&
	    !find_gap_top(sp, sp->layout_end, msp_align(size + size2, MSP_ALIGN)))
		return 0;
	return 1;
}

int msp_fixed_nr(struct msp_pool **pools, unsigned int *size, unsigned int **nr)
{
	unsigned int n0 = 0, n1 = 0;
	int st = 1;

	if (!pools || !size || (!pools[0] && !pools[1]))
		return 0;
	if (pools[0] && size[0] && nr && nr[0]) {
		n0 = nr_flow(pools[0], size[0]);
		if (!n0)
			st = -1;
	}
	if (pools[1] && size[1] && nr && nr[1]) {
		n1 = nr_flow(pools[1], size[1]);
		st = (!n0 || !n1) ? -2 : 1;
	}
	if (st != 1 && pools[0] && spare_serves(pools[0], size[0], pools[1], size[1])) {
		st = 1;
		if (!n0)
			n0 = 1;
		if (pools[1] && size[1] && !n1)
			n1 = 1;
	}
	if (nr && nr[0])
		*nr[0] = n0;
	if (nr && nr[1])
		*nr[1] = n1;
	return st;
}

unsigned int msp_alloc_cnt_by_fd(struct msp_pool *p, unsigned int size, unsigned int fd)
{
	struct msp_link *l;
	unsigned int n = 0;

	if (!p || p->type != MS_FIXED_BUF || !size)
		return 0;
	for (l = p->used.next; l != &p->used; l = l->next) {
		struct msp_buf *b = msp_entry(l, struct msp_buf, used);

		if (b->alloc_counter && b->alloc_fd == fd && b->size == size)
			n++;
	}
	return n;
}

/* the largest free stretch above the layouts (no buffer in use there) */
unsigned int msp_unused_size(struct msp_pool *p)
{
	unsigned long long lo, best = 0, top;
	struct msp_link *l;

	if (!p)
		return 0;
	lo = p->layout_end;
	top = (unsigned long long)p->pa + p->size;
	for (l = p->used.prev;; l = l->prev) {
		struct msp_buf *b = l != &p->used ? msp_entry(l, struct msp_buf, used) : NULL;
		unsigned long long g = lo;

		if (b && (unsigned long long)b->end + 1 > g)
			g = (unsigned long long)b->end + 1;
		if (top > g && top - g > best)
			best = top - g;
		if (!b || b->begin <= lo)
			break;
		if (b->begin < top)
			top = b->begin;
	}
	return (unsigned int)best;
}

/*
 * The vendor's ms_check_job_buf_id() only logs (and only when debugging
 * and the pool has flag 0x10) gs buffers of long-gone jobs; it always
 * returns 0. Here: the number of such buffers, for the caller to log.
 */
int msp_check_job_buf_id(struct msp_pool *p, unsigned int max_bid, unsigned int min_bid)
{
	struct msp_link *l;
	int n = 0;

	if (!p || max_bid < min_bid)
		return 0;
	for (l = p->used.next; l != &p->used; l = l->next) {
		struct msp_buf *b = msp_entry(l, struct msp_buf, used);
		unsigned int bid = (unsigned int)(b->user & 0xffffffff);

		if (bid && (b->owner_tag & MS_GS) && bid < min_bid &&
		    p->change_ver - b->layout_ver > 9 && MSP_NOW() - b->alloc_time > 30000)
			n++;
	}
	return n;
}

int msp_usage_in_order(struct msp_pool *p, int *count, fragment_t *frag)
{
	int n = 0, i;
	unsigned int k;

	if (!p || !count || !frag || p->type != MS_FIXED_BUF)
		return -1;
	if (p->cur)
		for (i = 0; i < p->cur->nsub; i++)
			n += p->cur->sub[i].nr;
	if (n > *count) {
		*count = n;
		return -1;
	}
	n = 0;
	/* sub-pools are laid out in address order, their buffers too */
	if (p->cur)
		for (i = 0; i < p->cur->nsub; i++)
			for (k = 0; k < p->cur->sub[i].nr; k++) {
				struct msp_buf *b = &p->cur->sub[i].bufs[k];

				frag[n].is_used = b->in_use;
				frag[n].ddr_id = p->ddr;
				frag[n].start_va = (unsigned int)b->va;
				frag[n].start_pa = b->pa;
				n++;
			}
	*count = n;
	return 0;
}

/* ---- waiters ---- */

static struct msp_waiter *waiter_new(int (*cb)(void *, int), void *priv, user_token_t user,
				     struct msp_pool *p, unsigned int size,
				     struct msp_pool *ratio, unsigned int ratio_size)
{
	struct msp_waiter *w = MSP_ZALLOC(sizeof(*w));

	if (!w)
		return NULL;
	msp_list_init(&w->link);
	w->cb = cb;
	w->priv = priv;
	w->user = user;
	w->pool = p;
	w->size = size;
	w->ratio_pool = ratio;
	w->ratio_size = ratio_size;
	w->layout_ver = p->cur ? p->cur->ver : 0;
	return w;
}

int msp_wait(struct msp_pool **pools, unsigned int *size, void *priv, user_token_t user,
	     int (*cb)(void *, int))
{
	struct msp_pool *p = pools[0], *r = pools[1];
	struct msp_waiter *w, *t = NULL;

	if (!p || p->type != MS_FIXED_BUF || !cb || !priv)
		return -1;
	if (r && r->type != MS_FIXED_BUF)
		return -1;
	if (!sub_exact(p->cur, size[0]) && !(p->by_user && sub_fit(p->cur, size[0])) &&
	    !(sub_exact(p->old, size[0]) && p->can_from_spare))
		return -1;
	if (!size[1])
		r = NULL;
	w = waiter_new(cb, priv, user, p, size[0], r, r ? size[1] : 0);
	if (!w)
		return -2;
	if (r) {
		t = waiter_new(cb, priv, user, r, size[1], p, size[0]);
		if (!t) {
			MSP_FREE(w);
			return -2;
		}
		w->twin = t;
		t->twin = w;
		msp_list_add_before(&t->link, &r->waiters);
	}
	msp_list_add_before(&w->link, &p->waiters);
	return 0;
}

static struct msp_waiter *find_waiter(struct msp_pool *p, user_token_t user)
{
	struct msp_link *l;

	for (l = p->waiters.next; l != &p->waiters; l = l->next) {
		struct msp_waiter *w = msp_entry(l, struct msp_waiter, link);

		if (w->user == user)
			return w;
	}
	return NULL;
}

static void waiter_drop(struct msp_waiter *w)
{
	if (w->twin) {
		msp_list_del(&w->twin->link);
		MSP_FREE(w->twin);
	}
	msp_list_del(&w->link);
	MSP_FREE(w);
}

int msp_cancel_wait(struct msp_pool *p, struct msp_pool *sub, user_token_t user)
{
	struct msp_waiter *w;
	int ret = -1;

	if (!p)
		return -1;
	w = find_waiter(p, user);
	if (w) {
		waiter_drop(w);
		ret = 1;
	}
	if (sub && sub != p) {
		w = find_waiter(sub, user);
		if (w) {
			waiter_drop(w);
			ret = 1;
		}
	}
	return ret;
}

unsigned int msp_query_wait(struct msp_pool *p)
{
	if (!p || msp_list_empty(&p->waiters))
		return 0;
	return (unsigned int)(msp_entry(p->waiters.next, struct msp_waiter, link)->user >> 32);
}

static int waiter_ready(struct msp_waiter *w)
{
	if (w->woken)
		return 0;
	if (!can_alloc(w->pool, w->size, 1))
		return 0;
	return !w->ratio_pool || can_alloc(w->ratio_pool, w->ratio_size, 1);
}

static int scan_pool(struct msp_pool *p, struct msp_wake *out)
{
	struct msp_link *l;

	for (l = p->waiters.next; l != &p->waiters; l = l->next) {
		struct msp_waiter *w = msp_entry(l, struct msp_waiter, link);

		if (!waiter_ready(w))
			continue;
		w->woken = 1;
		if (w->twin)
			w->twin->woken = 1;
		out->cb = w->cb;
		out->priv = w->priv;
		out->size = (int)w->size;
		return 1;
	}
	return 0;
}

int msp_wake_scan(struct msp_mgr *m, struct msp_pool *p, struct msp_wake *w)
{
	struct msp_link *l;
	int ddr;

	if (!p)
		return 0;
	if (scan_pool(p, w))
		return 1;
	/* space came back to the spare pool: any pool of the DDR may borrow it */
	ddr = p->ddr;
	if (m->ddr[ddr].spare != p)
		return 0;
	for (l = m->ddr[ddr].pools.next; l != &m->ddr[ddr].pools; l = l->next) {
		struct msp_pool *q = msp_entry(l, struct msp_pool, node);

		if (q != p && q->can_from_spare && scan_pool(q, w))
			return 1;
	}
	return 0;
}

/* ---- variable layouts ---- */

#define MSP_SLOT_MIN		0x5000
#define MSP_WIN_MIN		0x1000
#define MSP_WIN_MAX		0x4000000

/*
 * Slots sorted by size, one after the other from the start of the pool
 * (the first one page aligned). Too big for the pool: every slot shrinks
 * by the same ratio while it stays above its window; still too big: every
 * slot shrinks to its window; still too big: no layout (-1).
 */
int msp_varlen_layout(struct msp_pool *p, const ms_varlen_buf_des_t *des, int ver)
{
	ms_varlen_buf_des_t d[MSP_MAX_SLOT];
	struct msp_vlayout *l;
	unsigned long long total = 0;
	unsigned int room, addr;
	int n = 0, i, j, ret = 0;

	if (!p || p->type != MS_VARLEN_BUF || !des)
		return -1;
	while (des[n].size) {
		if (n == MSP_MAX_SLOT)
			return -1;
		d[n] = des[n];
		if (d[n].window_size > d[n].size || d[n].size < MSP_SLOT_MIN ||
		    d[n].window_size < MSP_WIN_MIN || d[n].window_size > MSP_WIN_MAX)
			return -1;
		total += d[n].size;
		n++;
	}
	for (i = 1; i < n; i++) {
		ms_varlen_buf_des_t t = d[i];

		for (j = i; j > 0 && d[j - 1].size > t.size; j--)
			d[j] = d[j - 1];
		d[j] = t;
	}
	room = p->size - p->layout_start - MSP_PAGE;	/* the first slot is page aligned */
	if (total > room) {
		unsigned long long unit = MSP_DIV64(total, 100);
		unsigned int ratio = unit ? (unsigned int)MSP_DIV64(room, unit) : 0;

		total = 0;
		for (i = 0; i < n; i++) {
			unsigned int nsz = (unsigned int)MSP_DIV64((unsigned long long)d[i].size *
								  ratio, 100);

			if (nsz > d[i].window_size)
				d[i].size = nsz;
			total += d[i].size;
		}
		if (total > room) {
			total = 0;
			for (i = 0; i < n; i++) {
				d[i].size = d[i].window_size;
				total += d[i].size;
			}
		}
		if (total > room)
			return -1;
		ret = 1;
	}
	l = MSP_ZALLOC(sizeof(*l));
	if (!l)
		return -1;
	msp_list_init(&l->link);
	addr = msp_align(p->pa + p->layout_start, MSP_PAGE);
	for (i = 0; i < n; i++) {
		struct msp_slot *s = &l->slot[i];

		s->id = d[i].slot_id;
		s->size = d[i].size;
		s->window = d[i].window_size;
		s->begin = addr;
		s->end = addr + s->size - 1;
		s->ubegin = s->uend = s->begin;	/* used area {start, start, 0} */
		s->usize = 0;
		s->va = p->va ? p->va + (s->begin - p->pa) : 0;
		addr = s->end + 1;
	}
	l->nslot = n;
	l->size = addr - (p->pa + p->layout_start);
	p->change_ver++;
	l->ver = p->change_ver;
	if (p->vold) {
		struct msp_vlayout *o = p->vold;

		p->vold = NULL;
		vlayout_put(p, o);
	}
	p->vold = p->vcur;
	p->vcur = l;
	p->gs_ver = ver;
	if (!(p->flags & MSP_FLAG_FORBID_FREE_POOL) && p->gs_ver > 1)
		p->can_from_spare = 1;
	p->layout_end = p->last_layout_end > addr ? p->last_layout_end : addr;
	p->last_layout_end = addr;
	if (addr > p->max_buf_end)
		p->max_buf_end = addr;
	return ret;
}

/* gs's clear: the given layout (usually empty) as both the old and the current one */
int msp_varlen_layout_clear(struct msp_pool *p, const ms_varlen_buf_des_t *des, int ver)
{
	static const ms_varlen_buf_des_t none[1];

	if (!p || p->type != MS_VARLEN_BUF)
		return -1;
	if (!des)
		des = none;
	if (msp_varlen_layout(p, des, ver) < 0)
		return -1;
	return msp_varlen_layout(p, des, ver);
}

static int slot_index(struct msp_vlayout *l, unsigned int id, unsigned int window)
{
	int i;

	if (!l)
		return -1;
	for (i = 0; i < l->nslot; i++)
		if (l->slot[i].id == id && (!window || l->slot[i].window == window))
			return i;
	return -1;
}

/* the first buffer in use overlapping [b, e], or NULL */
static struct msp_buf *hit(struct msp_pool *p, unsigned int b, unsigned int e)
{
	struct msp_link *l;

	for (l = p->used.next; l != &p->used; l = l->next) {
		struct msp_buf *x = msp_entry(l, struct msp_buf, used);

		if (range_hits(x->begin, x->end, b, e) ||
		    (x->end2 && range_hits(x->begin2, x->end2, b, e)))
			return x;
	}
	return NULL;
}

/* first free [pos, pos + sz) in [lo, hi], stepping over buffers in use */
static int first_fit(struct msp_pool *p, unsigned int lo, unsigned int hi, unsigned int sz,
		     unsigned int align, unsigned int *out)
{
	unsigned int pos = msp_align(lo, align);
	struct msp_buf *x;

	while (pos >= lo && pos <= hi && hi - pos + 1 >= sz) {
		x = hit(p, pos, pos + sz - 1);
		if (!x) {
			*out = pos;
			return 0;
		}
		pos = msp_align((x->end2 && range_hits(x->begin2, x->end2, pos, pos + sz - 1) ?
				 x->end2 : x->end) + 1, align);
	}
	return -1;
}

/*
 * Room for size bytes in the slot: after the last buffer handed out (the
 * ring position), else from the start of the slot up to it. Ring mode
 * (2-fragment buffers): page granularity; a buffer that does not fit at the
 * end of the slot continues at its start.
 */
static int slot_place(struct msp_pool *p, struct msp_slot *s, unsigned int size,
		      unsigned int *b0, unsigned int *e0, unsigned int *b1, unsigned int *e1)
{
	unsigned int align = p->ring_state ? MSP_PAGE : MSP_VAR_ALIGN;
	unsigned int need = msp_align(size, align);
	unsigned int tail = s->usize ? s->uend + 1 : s->begin, pos;

	*b1 = *e1 = 0;
	if (!first_fit(p, tail, s->end, need, align, &pos) ||
	    (!p->ring_state && !first_fit(p, s->begin, s->usize ? s->ubegin - 1 : s->end, need,
					  align, &pos))) {
		*b0 = pos;
		*e0 = pos + need - 1;
		return 0;
	}
	if (!p->ring_state)
		return -1;
	pos = msp_align(tail, MSP_PAGE);
	if (pos <= s->end && s->end - pos + 1 >= MSP_PAGE && !hit(p, pos, s->end)) {
		unsigned int rem = need - (s->end - pos + 1);

		if (rem && s->begin + rem - 1 < pos && !hit(p, s->begin, s->begin + rem - 1)) {
			*b0 = pos;
			*e0 = s->end;
			*b1 = s->begin;
			*e1 = s->begin + rem - 1;
			return 0;
		}
	}
	if (!first_fit(p, s->begin, s->end, need, MSP_PAGE, &pos)) {
		*b0 = pos;
		*e0 = pos + need - 1;
		return 0;
	}
	return -1;
}

static struct msp_buf *varlen_in(struct msp_pool *p, struct msp_vlayout *l, int i,
				 unsigned int size, user_token_t user, unsigned int tag)
{
	struct msp_slot *s = &l->slot[i];
	unsigned int b0, e0, b1, e1;
	struct msp_buf *b;

	if (s->need_complete)
		return NULL;	/* one uncompleted buffer per slot (the vendor panics) */
	if (slot_place(p, s, size, &b0, &e0, &b1, &e1) < 0)
		return NULL;
	b = MSP_ZALLOC(sizeof(*b));
	if (!b)
		return NULL;
	msp_list_init(&b->used);
	msp_list_init(&b->ulink);
	b->pool = p;
	b->begin = b->pa = b0;
	b->end = e0;
	b->size = e0 - b0 + 1;
	b->va = p->va ? p->va + (b0 - p->pa) : 0;
	if (e1) {
		b->begin2 = b->pa2 = b1;
		b->end2 = e1;
		b->size2 = e1 - b1 + 1;
		b->va2 = p->va ? p->va + (b1 - p->pa) : 0;
	}
	b->vlayout = l;
	b->slot = i;
	b->layout_ver = l->ver;
	b->slot_id = s->id;
	buf_take(p, b, MSP_VARLEN_MAGIC, user, NULL, tag, 0);
	b->need_complete = 1;
	l->busy++;
	s->used_counter++;
	s->need_complete = 1;
	s->ubegin = e1 ? b1 : b0;
	s->uend = e1 ? e1 : e0;
	s->usize = s->uend - s->ubegin + 1;
	s->bytes += b->size + b->size2;
	return b;
}

/* out of layout: from this pool's free space, then the spare pool's */
static struct msp_buf *varlen_out(struct msp_pool *p, unsigned int size, user_token_t user,
				  unsigned int tag, unsigned int slot_id)
{
	struct msp_buf *b = alloc_out(p, size, user, NULL, tag, 0);

	if (!b && p->can_from_spare) {
		struct msp_pool *sp = spare_of(p);

		if (sp)
			b = alloc_out(sp, size, user, NULL, tag, 0);
	}
	if (b) {
		b->magic = MSP_VARLEN_MAGIC;
		b->need_complete = 1;
		b->slot_id = slot_id;
		b->layout_ver = p->vcur ? p->vcur->ver : 0;
	}
	return b;
}

/*
 * *need_realloc 0: a probe, nothing is allocated; it becomes 1 when an
 * allocation could proceed (in a slot, or out of layout), and NULL is
 * returned. Otherwise a real allocation. In a layout only when size is the
 * slot's window. can_from_free is ignored, as by the vendor (the pool's
 * spare-pool permission decides).
 */
struct msp_buf *msp_varlen_alloc(struct msp_pool *p, unsigned int slot_id, unsigned int size,
				 unsigned char *need_realloc, user_token_t user,
				 int can_from_free, unsigned int tag)
{
	int probe = need_realloc && !*need_realloc, retried = 0, ic, io;
	struct msp_buf *b;

	(void)can_from_free;
	if (!p || p->type != MS_VARLEN_BUF || !size)
		return NULL;
again:
	ic = slot_index(p->vcur, slot_id, size);
	io = slot_index(p->vold, slot_id, size);
	if (probe) {
		/* a slot of the layout, or an out-of-layout allocation: either may go ahead */
		*need_realloc = 1;
		return NULL;
	}
	b = NULL;
	if (ic >= 0)
		b = varlen_in(p, p->vcur, ic, size, user, tag);
	if (!b && io >= 0 && (ic < 0 || p->can_from_spare))
		b = varlen_in(p, p->vold, io, size, user, tag);
	if (!b)
		b = varlen_out(p, size, user, tag, slot_id);
	if (!b && !retried && p->enc_out && size >= 0xA00A / 5) {
		retried = 1;
		size = size * 5 / 10;	/* the encoder output pool tries half once */
		goto again;
	}
	if (b)
		account(p, b);
	else
		p->alloc_fail++;
	return b;
}

/*
 * gs: the encoder wrote sz[0] bytes to fragment 0 and sz[1] to fragment 1;
 * each shrinks to its size rounded up to a page (but not past its end),
 * a fragment completed with 0 bytes goes away; the ring position follows.
 */
int msp_varlen_complete(struct msp_pool *p, unsigned int slot_id, struct msp_buf *b,
			const unsigned int *sz)
{
	unsigned int n0, n1, old = 0;
	struct msp_slot *s = NULL;

	if (!p || !b || !sz || !sz[0] || b->magic != MSP_VARLEN_MAGIC || !b->in_use)
		return -1;
	if (!b->need_complete)
		return 0;	/* "is completed, something wrong" */
	if (b->out_layout) {
		b->need_complete = 0;
		return 0;
	}
	n0 = msp_align(sz[0], MSP_PAGE);
	if (n0 > b->end - b->begin + 1)
		n0 = sz[0];
	if (n0 > b->end - b->begin + 1)
		return -1;
	n1 = 0;
	if (b->end2 && sz[1]) {
		n1 = msp_align(sz[1], MSP_PAGE);
		if (n1 > b->end2 - b->begin2 + 1)
			n1 = sz[1];
		if (n1 > b->end2 - b->begin2 + 1)
			return -1;
	}
	if (b->vlayout && b->slot >= 0 && (b->vlayout == b->pool->vcur || b->vlayout == b->pool->vold))
		s = &b->vlayout->slot[b->slot];
	if (s && s->id != slot_id)
		return -1;
	old = b->size + b->size2;
	b->end = b->begin + n0 - 1;
	b->size = sz[0];
	if (b->end2 && n1) {
		b->end2 = b->begin2 + n1 - 1;
		b->size2 = sz[1];
	} else {
		b->begin2 = b->end2 = b->pa2 = b->size2 = 0;
		b->va2 = 0;
	}
	if (b->pool->used_bytes >= old - (b->size + b->size2))
		b->pool->used_bytes -= old - (b->size + b->size2);
	b->need_complete = 0;
	if (s) {
		s->bytes = s->bytes >= old ? s->bytes - old + b->size + b->size2 : 0;
		s->ubegin = b->end2 ? b->begin2 : b->begin;
		s->uend = b->end2 ? b->end2 : b->end;
		s->usize = s->uend - s->ubegin + 1;
		s->need_complete = 0;
	}
	return 0;
}

int msp_varlen_used_counter(struct msp_pool *p, unsigned int slot_id)
{
	int i, n = 0;

	if (!p || p->type != MS_VARLEN_BUF)
		return -1;
	if (p->vcur) {
		i = slot_index(p->vcur, slot_id, 0);
		if (i < 0)
			return 0;
		n = p->vcur->slot[i].used_counter;
	}
	i = slot_index(p->vold, slot_id, 0);
	if (i >= 0)
		n += p->vold->slot[i].used_counter;
	return n;
}

int msp_reserve_varlen(struct msp_buf *b, unsigned int tag)
{
	if (!b || !b->pool)
		return -1;
	if (b->magic != MSP_VARLEN_MAGIC)
		return -2;
	if (b->alloc_counter < 1 || b->need_complete)
		return -1;
	b->owner_tag |= tag;
	b->free_tag &= ~tag;
	b->alloc_counter++;
	return 0;
}

struct msp_buf *msp_varlen_by_pa(struct msp_mgr *m, unsigned int pa)
{
	int i;
	struct msp_link *l, *k;

	for (i = 0; i < MSP_MAX_DDR; i++)
		for (l = m->ddr[i].pools.next; l != &m->ddr[i].pools; l = l->next) {
			struct msp_pool *p = msp_entry(l, struct msp_pool, node);

			for (k = p->used.next; k != &p->used; k = k->next) {
				struct msp_buf *b = msp_entry(k, struct msp_buf, used);

				if (b->magic == MSP_VARLEN_MAGIC && b->pa == pa)
					return b;
			}
		}
	return msp_detached_by_pa(m, pa, -1, MSP_VARLEN_MAGIC);
}

int msp_release_varlen(struct msp_mgr *m, unsigned int pa, unsigned int tag, int *freed,
		       struct msp_pool **pool)
{
	struct msp_buf *b;

	if (freed)
		*freed = 0;
	if (!pa)
		return -1;
	b = msp_varlen_by_pa(m, pa);
	if (!b)
		return -1;
	if (b->alloc_counter < 1 || b->need_complete)
		return -1;
	if (pool)
		*pool = b->pool;
	return msp_buf_free(m, b, tag, freed);
}

/* ---- user buffers (/dev/ms) ---- */

struct msp_buf *msp_user_alloc(struct msp_pool *p, unsigned int size, unsigned int tag,
			       const char *name)
{
	struct msp_buf *b;
	struct msp_mgr *m;

	if (!p || p->type != MS_FIXED_BUF || !size)
		return NULL;
	b = msp_fixed_alloc(p, size, 0, name && name[0] ? name : p->name, tag, MS_USR_FD, 0, 1);
	if (!b)
		return NULL;
	m = p->mgr;
	b->user_buf = 1;
	m->ddr[p->ddr].user_cnt++;
	msp_list_add_before(&b->ulink, &m->ddr[p->ddr].user_bufs);
	return b;
}

int msp_clear_lib_blk(struct msp_mgr *m, struct msp_pool *p, struct msp_pool **wake)
{
	int i, ret = 0, freed;

	if (wake)
		*wake = NULL;
	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_link *l, *n;

		if (p && p->ddr != i)
			continue;
		for (l = m->ddr[i].user_bufs.next; l != &m->ddr[i].user_bufs; l = n) {
			struct msp_buf *b = msp_entry(l, struct msp_buf, ulink);
			struct msp_pool *bp = b->pool;

			n = l->next;
			if ((p && bp != p) || !(b->owner_tag & MS_LIB))
				continue;
			ret = msp_buf_free(m, b, MS_LIB, &freed);
			if (ret < 0)
				return -1;
			if (freed && wake && bp)
				*wake = bp;
		}
	}
	return ret;
}

int msp_query_reserve_fd(struct msp_mgr *m, struct msp_pool *p, int n, unsigned int *fds)
{
	int i, cnt = 0;

	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_link *l;

		if (p && p->ddr != i)
			continue;
		for (l = m->ddr[i].user_bufs.next; l != &m->ddr[i].user_bufs; l = l->next) {
			struct msp_buf *b = msp_entry(l, struct msp_buf, ulink);

			if ((p && b->pool != p) || !(b->owner_tag & (TAG_PUSH_IN | TAG_PUSH_OUT)))
				continue;
			if (!fds) {
				cnt++;
				continue;
			}
			if (cnt >= n)
				return cnt;
			if (!b->alloc_fd || b->alloc_fd == MS_USR_FD)
				continue;
			fds[cnt++] = b->alloc_fd;
		}
	}
	return cnt;
}

int msp_pool_buf_info(struct msp_pool *p, ms_user_buf_info_t *info, int n)
{
	struct msp_link *l;
	int cnt = 0;

	if (!p)
		return 0;
	for (l = p->used.next; l != &p->used; l = l->next) {
		struct msp_buf *b = msp_entry(l, struct msp_buf, used);

		if (info && cnt < n) {
			info[cnt].phy_addr = b->pa;
			info[cnt].buf_size = b->size;
		}
		cnt++;
	}
	return info && cnt > n ? n : cnt;
}

unsigned long msp_pa_to_va(struct msp_mgr *m, unsigned int pa, int ddr)
{
	struct msp_pool *p = msp_pool_by_pa(m, pa, ddr);

	if (!p || !p->va)
		return 0;
	return p->va + (pa - p->pa);
}

/* ---- printing (/proc) ---- */

static const char *const tag_names[] = {
	"gs", "push_in", "usr", "push_out", "dump", "lib", "trig", "cap", "dec", "ecn",
	"h26xe", "jpge", "vpe", "di", "osg", "disp0", "disp1", "disp2", "disp3", "adec",
	"aenc", "dti", "dto", "ivs", "3dnr",
};

/* '/'-joined names of the tag bits, "-----" if none */
static const char *tag_str(unsigned int tags, char *buf, int len)
{
	int i, n = 0;

	buf[0] = 0;
	for (i = 0; i < (int)(sizeof(tag_names) / sizeof(tag_names[0])); i++) {
		int w;

		if (!(tags & (1u << i)))
			continue;
		w = snprintf(buf + n, len - n, "%s%s", n ? "/" : "", tag_names[i]);
		if (w < 0 || w >= len - n)
			break;
		n += w;
	}
	if (!n)
		snprintf(buf, len, "-----");
	return buf;
}

#define DASH124 "----------------------------------------------------------------------------------------------------------------------------\n"

static void show_flayout(struct msp_flayout *l, const char *title, struct msp_out *o)
{
	unsigned int total = 0;
	int i;

	o->printf(o->ctx, "\n  >> %s layout(Ver:%u)\n", title, l->ver);
	o->printf(o->ctx, "BUF Size    Number  Range                  Total Size  Used Count\n");
	for (i = 0; i < l->nsub; i++) {
		struct msp_subpool *s = &l->sub[i];

		o->printf(o->ctx, "%08u    %2u      0x%x-0x%x %8u     %2u\n", s->e_size, s->nr,
			  s->base, s->end, s->end - s->base + 1, s->nr_used);
		total += s->end - s->base + 1;
	}
	o->printf(o->ctx, "  ==>Total layout size: %uK\n", total >> 10);
}

static void show_buf_row(struct msp_buf *b, struct msp_out *o)
{
	char own[32], fr[32];

	o->printf(o->ctx,
		  "  %-8u     0x%08x-0x%08x     0x%08x %-8u 0x%04x  %-18s   %-4u   %-9s   %-5s\t0x%08x\n",
		  (unsigned int)(b->user & 0xffffffff), b->begin, b->end, b->pa, b->size,
		  b->alloc_time & 0xffff, b->name, b->layout_ver, tag_str(b->owner_tag, own, 32),
		  tag_str(b->free_tag, fr, 32), b->alloc_fd);
}

void msp_show_fixed(struct msp_pool *p, struct msp_out *o)
{
	struct msp_link *l;
	int n = 0;

	o->printf(o->ctx, "POOL:%s,can_from_spare_pool=%d,is_layout_by_user=%d\n", p->name,
		  p->can_from_spare, p->by_user);
	o->printf(o->ctx, "Type: fixed\n");
	o->printf(o->ctx, "Range: %#x-%#x/Size:%u Layout End:%#x\n", p->pa, pool_end(p), p->size,
		  p->layout_end);
	if (msp_list_empty(&p->waiters)) {
		o->printf(o->ctx, "Wait_list:  Empty\n");
	} else {
		o->printf(o->ctx, "Wait_list:\n");
		for (l = p->waiters.next; l != &p->waiters; l = l->next) {
			struct msp_waiter *w = msp_entry(l, struct msp_waiter, link);

			o->printf(o->ctx, "    -jid(%6u) bid(%6u) size(%8u)%s\n",
				  (unsigned int)(w->user >> 32), (unsigned int)w->user, w->size,
				  w->woken ? " woken" : "");
		}
	}
	o->printf(o->ctx, "buf_owner/call_free tag:\n"
		  "  lib(AP use get_blk/release_blk)\n"
		  "  push(AP use push_in hdal reserve)\n"
		  "  trig(AP use push_in reserve in callback)\n"
		  "  usr(AP use push_in reserve in preprocess)\n"
		  "  gs(buffer in gs module)\n"
		  "  cap,dec,ecn,h26xe,jpge,vpe,di,osg,disp0\n"
		  "  disp1,disp2,disp3,adec,aenc,dti,dto,ivs,3dnr(driver call em reserve)\n");
	if (p->old)
		show_flayout(p->old, "Old", o);
	if (p->cur)
		show_flayout(p->cur, "Current", o);
	else
		o->printf(o->ctx, "    ----no current layout----\n");
	o->printf(o->ctx, "  [All buf in allocated]\n" DASH124);
	o->printf(o->ctx, "  Bid          Range                     Usr_Addr   Size     Time    Name                Ver    buf_owner   call_free\talloc_fd\n");
	o->printf(o->ctx, DASH124);
	for (l = p->used.next; l != &p->used; l = l->next) {
		show_buf_row(msp_entry(l, struct msp_buf, used), o);
		n++;
	}
	o->printf(o->ctx, DASH124);
	o->printf(o->ctx, "Pool has %d buf be used ,total size %u\n", n, p->used_bytes);
}

static void show_vlayout(struct msp_vlayout *l, const char *title, struct msp_out *o)
{
	unsigned int total = 0;
	int i;

	o->printf(o->ctx, "\n  >> %s layout(Ver:%u)\n", title, l->ver);
	o->printf(o->ctx, "  Nr of Slots: %d\n" DASH124, l->nslot);
	o->printf(o->ctx, "    Slot_size  Window_size  Slot_range                   Used_range       Allocate_cnt   slot_id\n" DASH124);
	for (i = 0; i < l->nslot; i++) {
		struct msp_slot *s = &l->slot[i];

		o->printf(o->ctx, "  %8u   %8u       0x%08x-0x%08x    0x%08x-0x%08x %7d       0x%08x\n",
			  s->size, s->window, s->begin, s->end, s->ubegin, s->uend,
			  s->used_counter, s->id);
		total += s->size;
	}
	o->printf(o->ctx, "  ==>Total layout size: %uK\n", total >> 10);
}

void msp_show_varlen(struct msp_pool *p, struct msp_out *o)
{
	struct msp_link *l;
	unsigned int next = p->pa;

	o->printf(o->ctx, "\n\nPOOL:%s,can_from_spare_pool=%d,is_layout_by_user=%d ring_buf_enable=%d\n",
		  p->name, p->can_from_spare, p->by_user, p->ring_state);
	o->printf(o->ctx, "Type: varlen\nRange: %#x-%#x\nSize: %uK\n", p->pa, pool_end(p),
		  p->size >> 10);
	if (p->vold)
		show_vlayout(p->vold, "Old", o);
	if (p->vcur)
		show_vlayout(p->vcur, "Current", o);
	else
		o->printf(o->ctx, "    ----no current layout----\n\n");
	if (msp_list_empty(&p->used))
		return;
	o->printf(o->ctx, "  >> Usage Map\n" DASH124);
	o->printf(o->ctx, "   Bid      Range                       User          Size       Time     Slot id   Ver\n" DASH124);
	for (l = p->used.next; l != &p->used; l = l->next) {
		struct msp_buf *b = msp_entry(l, struct msp_buf, used);

		if (b->begin > next)
			o->printf(o->ctx, "  --------  0x%08x-0x%08x   ------------   %-8u     ------    %08x   ---\n",
				  next, b->begin - 1, b->begin - next, b->slot_id);
		o->printf(o->ctx, "  %-8u  0x%08x-0x%08x   0x%08x       %-8u  0x%04x     %08x %3u\n",
			  (unsigned int)(b->user & 0xffffffff), b->begin, b->end, b->pa, b->size,
			  b->alloc_time & 0xffff, b->slot_id, b->layout_ver);
		if (b->end2)
			o->printf(o->ctx, "  %-8u  0x%08x-0x%08x   0x%08x       %-8u  0x%04x     %08x %3u\n",
				  (unsigned int)(b->user & 0xffffffff), b->begin2, b->end2, b->pa2,
				  b->size2, b->alloc_time & 0xffff, b->slot_id, b->layout_ver);
		next = b->end + 1;
	}
}

void msp_show_max_used(struct msp_mgr *m, struct msp_out *o)
{
	int t, i;

	o->printf(o->ctx, "Pool_name                       Range                        Size     Max_layout_size  Max_alloc_size\n");
	o->printf(o->ctx, "----------------------------------------------------------------------------------------------------\n");
	for (t = 0; t < 2; t++)
		for (i = 0; i < MSP_MAX_DDR; i++) {
			struct msp_link *l;

			for (l = m->ddr[i].pools.next; l != &m->ddr[i].pools; l = l->next) {
				struct msp_pool *p = msp_entry(l, struct msp_pool, node);

				if (p->type != (t ? MS_VARLEN_BUF : MS_FIXED_BUF))
					continue;
				o->printf(o->ctx, "%-26s: %-#11x--%-#11x        %06uK   %6uK              %6uK\n",
					  p->name, p->pa, pool_end(p), p->size >> 10,
					  (p->max_buf_end - p->pa) >> 10, p->max_used_bytes >> 10);
			}
		}
}

void msp_count_reset(struct msp_mgr *m)
{
	int i, k;

	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_link *l;

		for (l = m->ddr[i].pools.next; l != &m->ddr[i].pools; l = l->next) {
			struct msp_pool *p = msp_entry(l, struct msp_pool, node);

			p->count_sampled = 0;
			if (p->cur)
				for (k = 0; k < p->cur->nsub; k++)
					memset(p->cur->sub[k].free_count, 0,
					       sizeof(p->cur->sub[k].free_count));
		}
	}
}

void msp_show_fixed_count(struct msp_mgr *m, struct msp_out *o)
{
	int i, k;

	o->printf(o->ctx, "    Size          free(0) free(1) free(2) free(>2)\n");
	o->printf(o->ctx, "  -------------------------------------------------\n");
	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_link *l;

		for (l = m->ddr[i].pools.next; l != &m->ddr[i].pools; l = l->next) {
			struct msp_pool *p = msp_entry(l, struct msp_pool, node);

			if (p->type != MS_FIXED_BUF || !p->cur || !p->count_sampled)
				continue;
			o->printf(o->ctx, "%s:\n", p->name);
			for (k = 0; k < p->cur->nsub; k++) {
				struct msp_subpool *s = &p->cur->sub[k];

				o->printf(o->ctx, "    %-8u      %-4u    %-4u    %-4u    %-4u \n",
					  s->e_size, s->free_count[0], s->free_count[1],
					  s->free_count[2], s->free_count[3]);
			}
			o->printf(o->ctx, "  -------------------------------------------------\n");
		}
	}
}

#define DASH98 "--------------------------------------------------------------------------------------------------\n"

void msp_show_user_bufs(struct msp_mgr *m, struct msp_out *o)
{
	int i;

	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_link *l;

		if (!m->ddr[i].user_cnt)
			continue;
		o->printf(o->ctx, "DDR(%d),  User_alloc_nu: %d\n", i, m->ddr[i].user_cnt);
		o->printf(o->ctx, "User buffer Info:\n" DASH98);
		o->printf(o->ctx, "User_begin  Range                   Size         Time        PoolName              fd\n" DASH98);
		for (l = m->ddr[i].user_bufs.next; l != &m->ddr[i].user_bufs; l = l->next) {
			struct msp_buf *b = msp_entry(l, struct msp_buf, ulink);

			o->printf(o->ctx, "0x%08x  0x%08x-0x%08x   %-8u     0x%4x      %-18s    %#x      %s\n",
				  b->pa, b->begin, b->end, b->end - b->begin + 1,
				  b->alloc_time & 0xffff, b->pool ? b->pool->name : "-",
				  b->alloc_fd, b->name);
		}
	}
}
