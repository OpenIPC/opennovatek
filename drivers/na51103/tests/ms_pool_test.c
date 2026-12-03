// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_ms: the buffer pools (ms/ms_pool_core.c). */
#include "host.h"

static int live;		/* allocations not freed yet */
static int fail_next;		/* make the next allocation fail */
static unsigned int now_ms;

void *msp_host_zalloc(size_t sz);
unsigned int msp_host_now(void);
static void counted_free(void *p);
#define free(p) counted_free(p)
#include "../ms/ms_pool_core.c"
#undef free

void *msp_host_zalloc(size_t sz)
{
	void *p;

	if (fail_next) {
		fail_next = 0;
		return NULL;
	}
	p = calloc(1, sz);
	if (p)
		live++;
	return p;
}

unsigned int msp_host_now(void)
{
	return ++now_ms;
}

static void counted_free(void *p)
{
	if (p)
		live--;
	free(p);
}

#define BASE	0x10000000u
#define MB	(1024u * 1024u)

static struct msp_mgr mgr;

static struct msp_pool *mk(const char *name, int type, unsigned int size, unsigned int pa, int flag)
{
	ms_pool_attribute_t a = { (char *)name, 0, type, size };
	struct msp_pool *p = NULL;
	int f = flag;

	CHECK_EQ(msp_pool_create(&mgr, &p, 1, &a, &f, pa), 0);
	return p;
}

static void test_create(void)
{
	ms_pool_attribute_t a[3] = {
		{ "main_a", 0, MS_FIXED_BUF, 2 * MB },
		{ "main_b", 0, MS_FIXED_BUF, 1 * MB },
		{ "bs", 0, MS_VARLEN_BUF, 1 * MB },
	};
	ms_pool_attribute_t bad = { "x", 1, MS_FIXED_BUF, MB };
	struct msp_pool *out[3], *q, *o2_dummy[2];
	int flags[3] = { 0, 0, 0 };

	msp_mgr_init(&mgr);
	CHECK_EQ(msp_pool_create(&mgr, out, 3, a, flags, BASE), 0);
	/* the fixed attributes share one pool, the variable one has its own */
	CHECK(out[0] == out[1]);
	CHECK(out[2] != out[0]);
	CHECK_EQ(out[0]->size, 4 * MB);
	CHECK_EQ(out[0]->type, MS_FIXED_BUF);
	CHECK_EQ(out[2]->type, MS_VARLEN_BUF);
	CHECK(msp_pool_by_name(&mgr, "main_b", 0) == out[0]);
	CHECK(msp_pool_by_name(&mgr, "bs", 0) == out[2]);
	CHECK(msp_pool_by_name(&mgr, "bs", 1) == NULL);
	CHECK(msp_pool_by_pa(&mgr, BASE + 4 * MB - 1, 0) != NULL);
	CHECK(msp_pool_by_pa(&mgr, BASE + 4 * MB, 0) == NULL);
	/* overlapping ranges are refused, in any way they overlap */
	CHECK_EQ(msp_pool_create(&mgr, &q, 1, &a[0], flags, BASE - MB), -1);
	CHECK_EQ(msp_pool_create(&mgr, &q, 1, &a[0], flags, BASE + MB), -1);
	/* mixed DDRs */
	{
		ms_pool_attribute_t m2[2] = { a[0], bad };
		struct msp_pool *o2[2];

		CHECK_EQ(msp_pool_create(&mgr, o2, 2, m2, flags, BASE + 64 * MB), -1);
	}
	/* sizes that wrap 32 bits, a range past 4 GiB */
	{
		ms_pool_attribute_t big[2] = { { "w1", 0, MS_FIXED_BUF, 0xfff00000u },
					       { "w2", 0, MS_FIXED_BUF, 0x00200000u } };

		CHECK_EQ(msp_pool_create(&mgr, o2_dummy, 2, big, flags, 0x1000), -1);
		CHECK_EQ(msp_pool_create(&mgr, o2_dummy, 1, &big[1], flags, 0xfff00000u), -1);
	}
	fail_next = 1;
	CHECK_EQ(msp_pool_create(&mgr, &q, 1, &bad, flags, BASE), -1);
	CHECK_EQ(msp_pool_destroy(&mgr, out[2]), 0);
	CHECK_EQ(msp_pool_destroy(&mgr, out[0]), 0);
	CHECK_EQ(msp_pool_destroy(&mgr, out[0]), -1);	/* gone */
	CHECK(msp_pool_by_name(&mgr, "main_a", 0) == NULL);
	CHECK_EQ(live, 0);
}

static void test_fixed_layout(void)
{
	ms_fixed_buf_des_t d[] = { { 1000, 2, 0 }, { 512, 3, 0 }, { 1000, 1, 0 }, { 0, 0, 0 } };
	ms_fixed_buf_des_t big[] = { { MB, 8, 0 }, { 0, 0, 0 } };
	ms_fixed_buf_des_t huge[] = { { MB, 2, 0 }, { 1024, 1000, 0 }, { 0, 0, 0 } };
	struct msp_pool *p;
	struct msp_flayout *l;

	msp_mgr_init(&mgr);
	p = mk("vpe", MS_FIXED_BUF, 4 * MB, BASE, 0);
	CHECK_EQ(msp_fixed_layout(p, d, 2, 0), 0);
	l = p->cur;
	CHECK(l != NULL);
	CHECK_EQ(l->nsub, 2);
	CHECK_EQ(l->sub[0].e_size, 512);
	CHECK_EQ(l->sub[0].nr, 3);
	CHECK_EQ(l->sub[1].e_size, 1000);
	CHECK_EQ(l->sub[1].nr, 3);	/* merged */
	CHECK_EQ(l->sub[0].bufs[0].pa, BASE);
	CHECK_EQ(l->sub[0].bufs[1].pa, BASE + 512);
	CHECK_EQ(l->sub[1].bufs[0].pa, BASE + 1536);
	CHECK_EQ(l->sub[1].bufs[1].pa, BASE + 2560);	/* 1000 rounded up to 256 */
	CHECK_EQ(p->gs_ver, 2);
	CHECK_EQ(p->can_from_spare, 1);	/* gs_ver > 1 */
	CHECK_EQ(p->layout_end, BASE + 1536 + 2 * 1024 + 1000);
	/* too big: counts scaled down */
	CHECK_EQ(msp_fixed_layout(p, big, 3, 0), 1);
	CHECK(p->cur->sub[0].nr <= 4 && p->cur->sub[0].nr >= 1);
	CHECK(p->old == l);
	/* cannot fit even scaled (a count stays at 1 at least) */
	{
		ms_fixed_buf_des_t no[] = { { 5 * MB, 1, 0 }, { 0, 0, 0 } };

		CHECK_EQ(msp_fixed_layout(p, no, 4, 0), -1);
	}
	CHECK_EQ(msp_fixed_layout(p, huge, 4, 0), 0);
	CHECK(msp_pool_destroy(&mgr, p) == 0);
	CHECK_EQ(live, 0);
}

static void test_fixed_alloc(void)
{
	ms_fixed_buf_des_t d[] = { { 4096, 2, 0 }, { 0, 0, 0 } };
	ms_fixed_buf_des_t d2[] = { { 8192, 2, 0 }, { 0, 0, 0 } };
	struct msp_pool *p;
	struct msp_buf *a, *b, *c, *e, *f;
	int freed;

	msp_mgr_init(&mgr);
	p = mk("vcap", MS_FIXED_BUF, 64 * 1024, BASE, 0);
	CHECK(msp_fixed_alloc(p, 4096, 0, "x", MS_GS, 1, 1, 1) != NULL);	/* no layout: from free space */
	msp_mgr_release(&mgr);
	CHECK_EQ(live, 0);

	msp_mgr_init(&mgr);
	p = mk("vcap", MS_FIXED_BUF, 64 * 1024, BASE, 0);
	CHECK_EQ(msp_fixed_layout(p, d, 1, 0), 0);
	a = msp_fixed_alloc(p, 4096, MS_USER_TOKEN(7, 1), "cap", MS_GS, 0x10001000, 1, 1);
	b = msp_fixed_alloc(p, 4096, MS_USER_TOKEN(7, 2), "cap", MS_GS, 0x10001000, 1, 1);
	CHECK(a && b && a != b);
	CHECK_EQ(a->pa, BASE);
	CHECK_EQ(b->pa, BASE + 4096);
	CHECK_EQ(a->magic, MSP_FIXED_MAGIC);
	CHECK_EQ(a->out_layout, 0);
	CHECK_EQ(p->used_bytes, 8192);
	CHECK_EQ(msp_alloc_cnt_by_fd(p, 4096, 0x10001000), 2);
	/* layout exhausted: out of layout, from the top of the pool */
	c = msp_fixed_alloc(p, 4096, MS_USER_TOKEN(8, 1), "cap", MS_GS, 0, 1, 1);
	CHECK(c != NULL);
	CHECK_EQ(c->out_layout, 1);
	CHECK_EQ(c->pa, BASE + 60 * 1024);
	CHECK(msp_buf_by_pa(&mgr, c->pa, 0) == c);
	/* wrong tag, reserve and free counts */
	CHECK_EQ(msp_buf_free(&mgr, a, MS_USR, &freed), -1);
	CHECK_EQ(msp_reserve(&mgr, a->pa + 100, MS_USR, 0, 0x55), 2);	/* any pa inside */
	CHECK_EQ(msp_reserve(&mgr, a->pa, MS_USR, 0, 0x55), -1);	/* double reserve */
	CHECK_EQ(msp_reserve(&mgr, BASE + 32 * 1024, MS_USR, 0, 0x55), -5);	/* no buffer */
	CHECK_EQ(msp_reserve(&mgr, BASE + MB, MS_USR, 0, 0x55), -1);	/* no pool */
	CHECK_EQ(a->alloc_fd, 0x10001000);	/* kept: it had one */
	CHECK_EQ(a->alloc_counter, 2);
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), 0);
	CHECK_EQ(freed, 0);
	CHECK_EQ(msp_release(&mgr, a->pa, MS_USR, 0, &freed, NULL), 0);
	CHECK_EQ(freed, 1);
	CHECK_EQ(a->magic, MSP_FREED_MAGIC);
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), -2);	/* double free */
	/* the buffer free the longest is handed out first */
	CHECK_EQ(msp_buf_free(&mgr, b, MS_GS, &freed), 0);
	e = msp_fixed_alloc(p, 4096, 0, "cap", MS_GS, 0, 1, 1);
	CHECK(e == a);
	/* a new layout over a buffer still in use: its overlapping buffers wait */
	CHECK_EQ(msp_fixed_layout(p, d2, 2, 0), 0);
	f = msp_fixed_alloc(p, 8192, 0, "cap", MS_GS, 0, 2, 1);
	CHECK(f != NULL);
	CHECK_EQ(f->pa, BASE + 8192);	/* the first 8K overlaps e */
	CHECK(msp_fixed_alloc(p, 8192, 0, "cap", MS_GS, 0, 2, 1)->out_layout == 1);
	/* jobs of the old version still get old-layout buffers */
	CHECK(msp_fixed_alloc(p, 4096, 0, "cap", MS_GS, 0, 1, 1) != NULL);
	CHECK_EQ(msp_buf_free(&mgr, e, MS_GS, &freed), 0);
	CHECK(msp_fixed_alloc(p, 8192, 0, "cap", MS_GS, 0, 2, 1)->pa == BASE);
	CHECK_EQ(msp_check_job_buf_id(p, 100, 1), 0);
	msp_mgr_release(&mgr);
	CHECK_EQ(live, 0);
}

static void test_spare(void)
{
	ms_fixed_buf_des_t d[] = { { 4096, 1, 0 }, { 0, 0, 0 } };
	struct msp_pool *p, *sp;
	struct msp_buf *a, *b;
	int freed;

	msp_mgr_init(&mgr);
	sp = mk("common", MS_FIXED_BUF, 64 * 1024, BASE + 16 * MB, 0);
	p = mk("enc", MS_FIXED_BUF, 4096, BASE, 0);
	CHECK(mgr.ddr[0].spare == sp);
	CHECK_EQ(msp_fixed_layout(p, d, 1, 0), 0);
	CHECK_EQ(p->can_from_spare, 0);	/* gs_ver 1 */
	a = msp_fixed_alloc(p, 4096, 0, "e", MS_GS, 0, 1, 1);
	CHECK(a != NULL);
	CHECK(msp_fixed_alloc(p, 4096, 0, "e", MS_GS, 0, 1, 1) == NULL);
	CHECK_EQ(msp_fixed_layout(p, d, 2, 0), 0);
	CHECK_EQ(p->can_from_spare, 1);
	b = msp_fixed_alloc(p, 4096, 0, "e", MS_GS, 0, 2, 1);
	CHECK(b != NULL);
	CHECK(b->pool == sp);
	CHECK_EQ(sp->used_bytes, 4096);
	msp_notify_from_gs(p, 2);
	CHECK_EQ(p->can_from_spare, 0);
	CHECK_EQ(msp_buf_free(&mgr, b, MS_GS, &freed), 0);
	CHECK_EQ(sp->used_bytes, 0);
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), 0);
	msp_mgr_release(&mgr);
	CHECK_EQ(live, 0);
}

static int woke;
static void *woke_priv;
static int wake_cb(void *priv, int size)
{
	woke = size;
	woke_priv = priv;
	return 0;
}

static void test_wait(void)
{
	ms_fixed_buf_des_t d[] = { { 4096, 1, 0 }, { 0, 0, 0 } };
	ms_fixed_buf_des_t d2[] = { { 1024, 1, 0 }, { 0, 0, 0 } };
	struct msp_pool *p, *r, *pools[2];
	unsigned int sz[2];
	struct msp_buf *a, *b;
	struct msp_wake w;
	int freed, job;

	msp_mgr_init(&mgr);
	p = mk("main", MS_FIXED_BUF, 4096, BASE, 0);
	r = mk("ratio", MS_FIXED_BUF, 1024, BASE + MB, 0);
	CHECK_EQ(msp_fixed_layout(p, d, 1, 0), 0);
	CHECK_EQ(msp_fixed_layout(r, d2, 1, 0), 0);
	a = msp_fixed_alloc(p, 4096, 0, "m", MS_GS, 0, 1, 1);
	b = msp_fixed_alloc(r, 1024, 0, "r", MS_GS, 0, 1, 1);
	CHECK(a && b);
	pools[0] = p;
	pools[1] = NULL;
	sz[0] = 2048;
	sz[1] = 0;
	CHECK_EQ(msp_wait(pools, sz, &job, MS_USER_TOKEN(9, 3), wake_cb), -1);	/* no such size */
	sz[0] = 4096;
	CHECK_EQ(msp_wait(pools, sz, NULL, MS_USER_TOKEN(9, 3), wake_cb), -1);
	pools[1] = r;
	sz[1] = 1024;
	CHECK_EQ(msp_wait(pools, sz, &job, MS_USER_TOKEN(9, 3), wake_cb), 0);
	CHECK_EQ(msp_query_wait(p), 9);
	CHECK_EQ(msp_query_wait(r), 9);
	/* the main buffer comes back, the ratio one is still held: not yet */
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), 0);
	CHECK_EQ(msp_wake_scan(&mgr, p, &w), 0);
	CHECK_EQ(msp_buf_free(&mgr, b, MS_GS, &freed), 0);
	CHECK_EQ(msp_wake_scan(&mgr, r, &w), 1);
	CHECK(w.priv == &job);
	CHECK_EQ(w.size, 1024);	/* the twin entry in the ratio pool answered */
	CHECK_EQ(w.cb(w.priv, w.size), 0);
	CHECK_EQ(woke, 1024);
	/* woken once only, until cancelled */
	CHECK_EQ(msp_wake_scan(&mgr, p, &w), 0);
	CHECK_EQ(msp_cancel_wait(p, r, MS_USER_TOKEN(9, 3)), 1);
	CHECK_EQ(msp_cancel_wait(p, r, MS_USER_TOKEN(9, 3)), -1);
	CHECK_EQ(msp_query_wait(p), 0);
	CHECK_EQ(msp_query_wait(r), 0);
	/* a waiter left at destruction is dropped with its pool */
	pools[1] = NULL;
	sz[1] = 0;
	CHECK_EQ(msp_wait(pools, sz, &job, MS_USER_TOKEN(10, 1), wake_cb), 0);
	msp_mgr_release(&mgr);
	CHECK_EQ(live, 0);
}

static void test_queries(void)
{
	ms_fixed_buf_des_t d[] = { { 4096, 2, 0 }, { 0, 0, 0 } };
	ms_fixed_buf_des_t d2[] = { { 1024, 1, 0 }, { 0, 0, 0 } };
	struct msp_pool *p, *r, *pools[2] = { 0, 0 };
	unsigned int sz[2] = { 0, 0 }, n0 = 99, n1 = 99, *nr[2] = { &n0, &n1 };
	fragment_t fr[4];
	int count = 1;
	struct msp_buf *a;

	msp_mgr_init(&mgr);
	p = mk("main", MS_FIXED_BUF, 64 * 1024, BASE, 0);
	r = mk("ratio", MS_FIXED_BUF, 1024, BASE + MB, 0);
	CHECK_EQ(msp_fixed_layout(p, d, 1, 0), 0);
	CHECK_EQ(msp_fixed_layout(r, d2, 1, 0), 0);
	pools[0] = p;
	sz[0] = 4096;
	CHECK_EQ(msp_fixed_nr(pools, sz, nr), 1);
	CHECK_EQ(n0, 2);
	a = msp_fixed_alloc(p, 4096, 0, "m", MS_GS, 0, 1, 1);
	CHECK_EQ(msp_fixed_nr(pools, sz, nr), 1);
	CHECK_EQ(n0, 1);
	pools[1] = r;
	sz[1] = 1024;
	msp_fixed_alloc(r, 1024, 0, "r", MS_GS, 0, 1, 1);
	CHECK_EQ(msp_fixed_nr(pools, sz, nr), -2);
	CHECK_EQ(n1, 0);
	sz[0] = 333;
	CHECK_EQ(msp_fixed_nr(pools, sz, nr), -2);
	pools[1] = NULL;
	CHECK_EQ(msp_fixed_nr(pools, sz, nr), -1);
	CHECK_EQ(n0, 0);
	CHECK_EQ(msp_usage_in_order(p, &count, fr), -1);
	CHECK_EQ(count, 2);
	CHECK_EQ(msp_usage_in_order(p, &count, fr), 0);
	CHECK_EQ(fr[0].is_used, 1);
	CHECK_EQ(fr[0].start_pa, a->pa);
	CHECK_EQ(fr[1].is_used, 0);
	CHECK_EQ(msp_unused_size(p), 64 * 1024 - 8192);
	msp_fixed_alloc(p, 4096, 0, "m", MS_GS, 0, 1, 1);
	CHECK(msp_fixed_alloc(p, 4096, 0, "m", MS_GS, 0, 1, 1)->out_layout);	/* at the top */
	CHECK_EQ(msp_unused_size(p), 64 * 1024 - 8192 - 4096);
	CHECK_EQ(msp_alloc_cnt_by_fd(p, 4096, 0), 3);
	CHECK_EQ(msp_alloc_cnt_by_fd(p, 0, 0), 0);
	CHECK_EQ(msp_pa_to_va(&mgr, BASE + 5, 0), 0);	/* host pools have no mapping */
	msp_mgr_release(&mgr);
	CHECK_EQ(live, 0);
}

#define KB	1024u

static void test_varlen(void)
{
	ms_varlen_buf_des_t d[] = { { 64 * KB, 16 * KB, 0x200 }, { 32 * KB, 8 * KB, 0x100 },
				    { 0, 0, 0 } };
	ms_varlen_buf_des_t bad[] = { { 16 * KB, 8 * KB, 1 }, { 0, 0, 0 } };	/* slot < 20K */
	ms_varlen_buf_des_t big[] = { { 512 * KB, 16 * KB, 1 }, { 512 * KB, 8 * KB, 2 },
				      { 0, 0, 0 } };
	unsigned int c[2];
	struct msp_pool *p;
	struct msp_buf *a, *b, *e;
	unsigned char rl;
	int freed;
	unsigned int s1;

	msp_mgr_init(&mgr);
	p = mk("enc_out_ddr0", MS_VARLEN_BUF, 256 * KB, BASE, 0);
	CHECK_EQ(p->enc_out, 1);
	CHECK_EQ(msp_varlen_layout(p, bad, 1), -1);
	CHECK_EQ(msp_varlen_layout(p, d, 1), 0);
	CHECK_EQ(p->vcur->nslot, 2);
	CHECK_EQ(p->vcur->slot[0].id, 0x100);	/* sorted by size */
	CHECK_EQ(p->vcur->slot[0].begin, BASE);
	s1 = BASE + 32 * KB;
	CHECK_EQ(p->vcur->slot[1].begin, s1);
	/* a probe allocates nothing and says go */
	rl = 0;
	CHECK(msp_varlen_alloc(p, 0x200, 16 * KB, &rl, 0, 0, MS_GS) == NULL);
	CHECK_EQ(rl, 1);
	a = msp_varlen_alloc(p, 0x200, 16 * KB, &rl, MS_USER_TOKEN(1, 1), 0, MS_GS);
	CHECK(a != NULL);
	CHECK_EQ(a->pa, s1);
	CHECK_EQ(a->size, 16 * KB);
	CHECK_EQ(a->out_layout, 0);
	CHECK_EQ(msp_varlen_used_counter(p, 0x200), 1);
	/* one uncompleted buffer per slot: the next goes out of layout */
	b = msp_varlen_alloc(p, 0x200, 16 * KB, &rl, 0, 0, MS_GS);
	CHECK(b && b->out_layout);
	CHECK_EQ(b->pa, BASE + 256 * KB - 16 * KB);
	CHECK_EQ(msp_buf_free(&mgr, b, MS_GS, &freed), 0);
	CHECK_EQ(msp_reserve_varlen(a, MS_USR), -1);	/* not completed */
	c[0] = 0;
	c[1] = 0;
	CHECK_EQ(msp_varlen_complete(p, 0x200, a, c), -1);	/* nothing written */
	c[0] = 5000;
	CHECK_EQ(msp_varlen_complete(p, 0x200, a, c), 0);
	CHECK_EQ(a->end, s1 + 8 * KB - 1);	/* a page multiple */
	CHECK_EQ(a->size, 5000);
	CHECK_EQ(msp_varlen_complete(p, 0x200, a, c), 0);	/* twice: ignored */
	b = msp_varlen_alloc(p, 0x200, 16 * KB, &rl, 0, 0, MS_GS);
	CHECK(b && b->pa == s1 + 8 * KB);	/* the ring goes on */
	c[0] = 16 * KB;
	CHECK_EQ(msp_varlen_complete(p, 0x200, b, c), 0);
	e = msp_varlen_alloc(p, 0x200, 16 * KB, &rl, 0, 0, MS_GS);
	CHECK(e && e->pa == s1 + 24 * KB);
	CHECK_EQ(msp_varlen_complete(p, 0x200, e, c), 0);
	/* 24K left at the end of the slot */
	CHECK_EQ(msp_reserve_varlen(e, MS_USR), 0);
	CHECK_EQ(e->alloc_counter, 2);
	CHECK_EQ(msp_release_varlen(&mgr, e->pa, MS_USR, &freed, NULL), 0);
	CHECK_EQ(freed, 0);
	CHECK_EQ(msp_release_varlen(&mgr, e->pa + 4, MS_GS, &freed, NULL), -1);	/* exact pa */
	CHECK_EQ(msp_release_varlen(&mgr, e->pa, MS_GS, &freed, NULL), 0);
	CHECK_EQ(freed, 1);
	CHECK_EQ(msp_varlen_used_counter(p, 0x200), 2);
	/* another size than the window: not in the layout */
	e = msp_varlen_alloc(p, 0x200, 4 * KB, &rl, 0, 0, MS_GS);
	CHECK(e && e->out_layout);
	CHECK_EQ(msp_buf_free(&mgr, e, MS_GS, &freed), 0);
	/* the slot empties: the ring starts over */
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), 0);
	CHECK_EQ(msp_buf_free(&mgr, b, MS_GS, &freed), 0);
	CHECK_EQ(p->vcur->slot[1].usize, 0);
	CHECK_EQ(p->vcur->slot[1].uend, s1);
	/* freed before completion: completed with a page */
	a = msp_varlen_alloc(p, 0x200, 16 * KB, &rl, 0, 0, MS_GS);
	CHECK(a && a->pa == s1);
	b = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
	CHECK(b && b->pa == BASE);
	c[0] = 8 * KB;
	CHECK_EQ(msp_varlen_complete(p, 0x100, b, c), 0);
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), 0);
	CHECK_EQ(p->vcur->slot[1].need_complete, 0);
	/* ring mode: the end of the slot and its start make one buffer */
	p->ring_state = 1;
	a = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
	CHECK(a && a->pa == BASE + 8 * KB);
	c[0] = 8 * KB;
	CHECK_EQ(msp_varlen_complete(p, 0x100, a, c), 0);
	CHECK_EQ(msp_buf_free(&mgr, b, MS_GS, &freed), 0);
	b = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
	CHECK(b && b->pa == BASE + 16 * KB);
	c[0] = 12 * KB;
	CHECK_EQ(msp_varlen_complete(p, 0x100, b, c), -1);	/* more than it has */
	c[0] = 7 * KB;
	CHECK_EQ(msp_varlen_complete(p, 0x100, b, c), 0);
	e = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
	CHECK(e != NULL);
	CHECK_EQ(e->pa, BASE + 24 * KB);
	CHECK_EQ(e->size, 8 * KB);
	CHECK_EQ(e->pa2, 0);
	c[0] = 8 * KB;
	CHECK_EQ(msp_varlen_complete(p, 0x100, e, c), 0);
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), 0);
	{
		struct msp_buf *w = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);

		/* 0 bytes left at the end: from the start */
		CHECK(w && w->pa == BASE && w->pa2 == 0);
		c[0] = 4 * KB;
		CHECK_EQ(msp_varlen_complete(p, 0x100, w, c), 0);
		CHECK_EQ(msp_buf_free(&mgr, e, MS_GS, &freed), 0);
		CHECK_EQ(msp_buf_free(&mgr, b, MS_GS, &freed), 0);
		/* now: w at 0..4K; ring position 4K; a buffer of 8K fits contiguously */
		e = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
		CHECK(e && e->pa == BASE + 4 * KB);
		c[0] = 8 * KB;
		CHECK_EQ(msp_varlen_complete(p, 0x100, e, c), 0);
		b = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
		CHECK(b && b->pa == BASE + 12 * KB);
		CHECK_EQ(msp_varlen_complete(p, 0x100, b, c), 0);
		a = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
		CHECK(a && a->pa == BASE + 20 * KB);
		CHECK_EQ(msp_varlen_complete(p, 0x100, a, c), 0);
		CHECK_EQ(msp_buf_free(&mgr, w, MS_GS, &freed), 0);
		/* 4K at the end, 4K at the start: two fragments */
		w = msp_varlen_alloc(p, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
		CHECK(w != NULL);
		CHECK_EQ(w->pa, BASE + 28 * KB);
		CHECK_EQ(w->size, 4 * KB);
		CHECK_EQ(w->pa2, BASE);
		CHECK_EQ(w->size2, 4 * KB);
		c[0] = 4 * KB;
		c[1] = 1000;
		CHECK_EQ(msp_varlen_complete(p, 0x100, w, c), 0);
		CHECK_EQ(w->size2, 1000);
		CHECK_EQ(w->end2, BASE + 4 * KB - 1);
		CHECK_EQ(msp_buf_free(&mgr, w, MS_GS, &freed), 0);
	}
	/* too big: reduced, then reduced to the windows, then refused */
	CHECK_EQ(msp_varlen_layout(p, big, 2), 1);
	CHECK(p->vcur->slot[0].size < 512 * KB);
	{
		ms_varlen_buf_des_t huge[] = { { 300 * KB, 253 * KB, 1 }, { 0, 0, 0 } };

		CHECK_EQ(msp_varlen_layout(p, huge, 3), -1);
	}
	/* layout changes with buffers in use: kept until they are freed */
	CHECK_EQ(msp_varlen_layout(p, d, 4), 0);
	CHECK(!msp_list_empty(&p->retired));
	CHECK_EQ(msp_buf_free(&mgr, e, MS_GS, &freed), 0);
	CHECK_EQ(msp_buf_free(&mgr, b, MS_GS, &freed), 0);
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), 0);
	CHECK(msp_list_empty(&p->retired));
	CHECK_EQ(msp_varlen_layout_clear(p, NULL, 5), 0);
	CHECK_EQ(p->vcur->nslot, 0);
	msp_mgr_release(&mgr);
	CHECK_EQ(live, 0);
}

static int map_refs;
static int map_token;

static void *test_map_get(struct msp_pool *p)
{
	(void)p;
	map_refs++;
	return &map_token;
}

static void test_map_put(void *map)
{
	CHECK(map == &map_token);
	map_refs--;
}

static void test_user(void)
{
	ms_fixed_buf_des_t d[] = { { 4096, 1, 0 }, { 0, 0, 0 } };
	struct msp_pool *p, *q;
	struct msp_buf *a, *b, *c;
	unsigned int fds[4];
	ms_user_buf_info_t info[4];
	int freed;
	struct msp_pool *w;

	msp_mgr_init(&mgr);
	p = mk("usr", MS_FIXED_BUF, 64 * 1024, BASE, 0);
	q = mk("usr2", MS_FIXED_BUF, 64 * 1024, BASE + MB, 0);
	CHECK_EQ(msp_fixed_layout(p, d, 1, 0), 0);
	a = msp_user_alloc(p, 4096, MS_LIB, "app");
	b = msp_user_alloc(p, 8192, MS_USR, NULL);
	c = msp_user_alloc(q, 100, MS_LIB, "");
	CHECK(a && b && c);
	CHECK_EQ(a->out_layout, 0);
	CHECK_EQ(b->out_layout, 1);
	CHECK_EQ(a->alloc_fd, MS_USR_FD);
	CHECK(!strcmp(b->name, "usr"));
	CHECK_EQ(mgr.ddr[0].user_cnt, 3);
	CHECK_EQ(msp_pool_buf_info(p, info, 4), 2);
	CHECK_EQ(info[0].phy_addr, a->pa);
	CHECK_EQ(msp_pool_buf_info(p, info, 1), 1);
	/* pushed as an output of a job, with a path tag */
	CHECK_EQ(msp_reserve(&mgr, b->pa, 0x01000000, 0, 0xFEFEFEF1), 2);
	CHECK_EQ(b->owner_tag & 0x8, 0x8);
	CHECK_EQ(msp_reserve(&mgr, b->pa, 0x02000000, 0, 0xFEFEFEF1), -1);	/* output twice */
	CHECK_EQ(msp_reserve(&mgr, a->pa, 0x01000000, 0, 0x30001000), 2);
	CHECK_EQ(msp_query_reserve_fd(&mgr, NULL, 0, NULL), 1);
	CHECK_EQ(msp_query_reserve_fd(&mgr, NULL, 4, fds), 0);	/* its fd is MS_USR_FD */
	/* clear: only MS_LIB buffers */
	CHECK_EQ(msp_clear_lib_blk(&mgr, q, &w), 0);
	CHECK(w == q);
	CHECK_EQ(mgr.ddr[0].user_cnt, 2);
	CHECK_EQ(msp_clear_lib_blk(&mgr, NULL, &w), 0);
	CHECK_EQ(a->alloc_counter, 1);	/* the path reservation is left */
	CHECK_EQ(msp_buf_free(&mgr, a, MS_JPG, &freed), 0);	/* tag 2 may drop it */
	CHECK_EQ(freed, 1);
	CHECK_EQ(msp_buf_free(&mgr, b, MS_PUSH, &freed), 0);
	CHECK_EQ(msp_buf_free(&mgr, b, MS_USR, &freed), 0);
	CHECK_EQ(freed, 1);
	CHECK_EQ(mgr.ddr[0].user_cnt, 0);
	/* a pool destroyed with buffers held: they stay valid to free */
	a = msp_fixed_alloc(p, 4096, 0, "x", MS_GS, 0, 1, 1);
	b = msp_fixed_alloc(p, 4096, 0, "x", MS_GS, 0, 1, 1);
	c = msp_user_alloc(p, 4096, MS_LIB, "app");
	CHECK(a && b && c && !b->flayout);
	mgr.map_get = test_map_get;
	mgr.map_put = test_map_put;
	map_refs = 0;
	CHECK_EQ(msp_pool_destroy(&mgr, p), 0);
	CHECK_EQ(map_refs, 3);		/* each detached buffer keeps the mapping */
	CHECK_EQ(msp_buf_free(&mgr, a, MS_GS, &freed), 0);
	CHECK_EQ(map_refs, 2);
	/* found by address (the release paths, /dev/ms's free) */
	CHECK(msp_buf_by_pa(&mgr, b->pa + 1, 0) == b);
	CHECK(msp_buf_by_pa(&mgr, c->pa, 0) == c);
	CHECK_EQ(msp_release(&mgr, b->pa, MS_GS, 0, &freed, NULL), 0);
	CHECK_EQ(map_refs, 1);
	CHECK_EQ(mgr.ddr[0].user_cnt, 1);
	msp_mgr_release(&mgr);	/* c still held */
	CHECK_EQ(map_refs, 0);
	mgr.map_get = NULL;
	mgr.map_put = NULL;
	CHECK_EQ(live, 0);
}

static char outbuf[65536];
static size_t outlen;
static void out_printf(void *ctx, const char *fmt, ...)
{
	va_list ap;

	(void)ctx;
	va_start(ap, fmt);
	outlen += vsnprintf(outbuf + outlen, sizeof(outbuf) - outlen, fmt, ap);
	va_end(ap);
}

static void test_show(void)
{
	ms_fixed_buf_des_t d[] = { { 4096, 2, 0 }, { 0, 0, 0 } };
	ms_varlen_buf_des_t v[] = { { 32 * KB, 8 * KB, 0x100 }, { 0, 0, 0 } };
	struct msp_out o = { out_printf, NULL };
	struct msp_pool *p, *q;
	unsigned char rl = 1;

	msp_mgr_init(&mgr);
	p = mk("vcap0", MS_FIXED_BUF, 64 * 1024, BASE, 0);
	q = mk("venc", MS_VARLEN_BUF, 64 * 1024, BASE + MB, 0);
	CHECK_EQ(msp_fixed_layout(p, d, 1, 0), 0);
	CHECK_EQ(msp_fixed_layout(p, d, 2, 0), 0);
	CHECK_EQ(msp_varlen_layout(q, v, 1), 0);
	msp_fixed_alloc(p, 4096, MS_USER_TOKEN(3, 4), "cap0", MS_GS, 0, 2, 1);
	msp_user_alloc(p, 4096, MS_LIB, "app");
	msp_varlen_alloc(q, 0x100, 8 * KB, &rl, 0, 0, MS_GS);
	msp_show_fixed(p, &o);
	CHECK(strstr(outbuf, "POOL:vcap0,can_from_spare_pool=1,is_layout_by_user=0") != NULL);
	CHECK(strstr(outbuf, ">> Old layout(Ver:1)") != NULL);
	CHECK(strstr(outbuf, "gs") != NULL);
	CHECK(strstr(outbuf, "Pool has 2 buf be used ,total size 8192") != NULL);
	outlen = 0;
	msp_show_varlen(q, &o);
	CHECK(strstr(outbuf, "Type: varlen") != NULL);
	CHECK(strstr(outbuf, "00000100") != NULL);
	outlen = 0;
	msp_show_max_used(&mgr, &o);
	CHECK(strstr(outbuf, "vcap0") && strstr(outbuf, "venc"));
	outlen = 0;
	msp_show_fixed_count(&mgr, &o);
	CHECK(strstr(outbuf, "vcap0:") != NULL);
	msp_count_reset(&mgr);
	outlen = 0;
	msp_show_fixed_count(&mgr, &o);
	CHECK(strstr(outbuf, "vcap0:") == NULL);
	outlen = 0;
	msp_show_user_bufs(&mgr, &o);
	CHECK(strstr(outbuf, "DDR(0),  User_alloc_nu: 1") != NULL);
	msp_mgr_release(&mgr);
	CHECK_EQ(live, 0);
}

int main(void)
{
	test_create();
	test_fixed_layout();
	test_fixed_alloc();
	test_spare();
	test_wait();
	test_queries();
	test_varlen();
	test_user();
	test_show();
	TEST_DONE();
}
