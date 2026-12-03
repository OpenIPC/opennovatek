// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_ms: the object caches. */
#include "host.h"

static int live;		/* allocations not freed yet */
static int fail_next;		/* make the next allocation fail */

void *msc_host_zalloc(size_t sz);
static void counted_free(void *p);
#define free(p) counted_free(p)
#include "../ms/ms_cache.c"
#undef free

void *msc_host_zalloc(size_t sz)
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

static void counted_free(void *p)
{
	if (p)
		live--;
	free(p);
}

static struct msc_cache c;

static void test_basic(void)
{
	void *a, *b, *x, *y;

	CHECK_EQ(msc_init(&c, 0, 4, 0, "zero"), -1);
	CHECK_EQ(msc_init(&c, 100, 2, 0, "T_basic"), 0);
	CHECK_EQ(live, 1);			/* one reserve block */
	CHECK(!strcmp(c.name, "T_basic"));
	CHECK_EQ(c.all, 2);
	CHECK_EQ(c.ready, 2);
	CHECK_EQ(c.item_size % 8, 0);
	CHECK(msc_alloc(&c, 99) == NULL);	/* the size must be the cache's */
	a = msc_alloc(&c, 100);
	b = msc_alloc(&c, 100);
	CHECK(a && b && a != b);
	CHECK_EQ((unsigned long)a % 8, 0);
	CHECK_EQ(c.running, 2);
	CHECK_EQ(c.ready, 0);
	CHECK(msc_alloc(&c, 100) == NULL);	/* no extension */
	memset(a, 0xaa, 100);			/* the whole object is usable */
	memset(b, 0xbb, 100);
	CHECK_EQ(msc_item_of(a)->magic, MSC_ITEM_MAGIC);
	CHECK_EQ(msc_free(&c, a), 0);
	CHECK_EQ(msc_free(&c, a), -1);		/* double free */
	x = malloc(200);
	CHECK_EQ(msc_free(&c, (char *)x + sizeof(struct msc_item)), -1);
	free(x);
	y = msc_alloc(&c, 100);
	CHECK(y == a);				/* reused */
	CHECK_EQ(c.max_running, 2);
	CHECK_EQ(msc_release(&c), 2);		/* two still handed out */
	CHECK_EQ(live, 0);
	CHECK(!msc_valid(&c));
	CHECK(msc_alloc(&c, 100) == NULL);
}

static void test_extend(void)
{
	void *p[20];
	int i;

	CHECK_EQ(msc_init(&c, 64, 10, 1, "T_extend"), 0);
	/* defaults 90 / 20: extend below 1 free object, by 2 */
	CHECK_EQ(c.lack, 1);
	CHECK_EQ(c.extend, 2);
	for (i = 0; i < 9; i++)
		p[i] = msc_alloc(&c, 64);
	CHECK_EQ(c.extend_pending, 0);
	p[9] = msc_alloc(&c, 64);		/* last reserve object: 0 left < 1 */
	CHECK_EQ(c.extend_pending, 1);
	c.extend_pending = 0;
	p[10] = msc_alloc(&c, 64);		/* on demand */
	CHECK(p[10] != NULL);
	CHECK_EQ(c.all, 11);
	CHECK_EQ(c.extended, 1);
	CHECK_EQ(live, 2);
	/* background extension, in two steps */
	for (i = 0; i < c.extend; i++) {
		struct msc_item *it = msc_new_item(&c, 0);

		CHECK(it != NULL);
		msc_add_ready(&c, it);
	}
	CHECK_EQ(c.all, 13);
	CHECK_EQ(c.ready, 2);
	p[11] = msc_alloc(&c, 64);
	p[12] = msc_alloc(&c, 64);
	fail_next = 1;
	CHECK(msc_alloc(&c, 64) == NULL);	/* out of memory */
	for (i = 0; i < 13; i++)
		CHECK_EQ(msc_free(&c, p[i]), 0);
	CHECK_EQ(c.ready, 13);
	CHECK_EQ(msc_release(&c), 0);
	CHECK_EQ(live, 0);			/* on-demand objects are freed too */
}

static void test_config(void)
{
	CHECK_EQ(msc_init(&c, 8, 100, 1, "T_cfg"), 0);
	CHECK_EQ(c.lack, 10);
	CHECK_EQ(c.extend, 20);
	CHECK_EQ(msc_config(&c, 50, 5), 0);
	CHECK_EQ(c.lack, 50);
	CHECK_EQ(c.extend, 5);
	CHECK_EQ(msc_config(&c, 101, 5), -1);
	CHECK_EQ(msc_config(&c, 100, 0), 0);
	CHECK_EQ(c.lack, 1);			/* at least 1 when the threshold is set */
	CHECK_EQ(c.extend, 0);
	msc_release(&c);
	CHECK_EQ(msc_init(&c, 8, 3, 1, "T_small"), 0);
	CHECK_EQ(c.lack, 1);
	CHECK_EQ(c.extend, 1);
	msc_release(&c);
	/* big objects never grow the cache */
	CHECK_EQ(msc_init(&c, 40000, 1, 1, "T_big"), 0);
	CHECK_EQ(c.can_extend, 0);
	CHECK(msc_alloc(&c, 40000) != NULL);
	CHECK(msc_alloc(&c, 40000) == NULL);
	msc_release(&c);
	/* no reserve: everything on demand */
	CHECK_EQ(msc_init(&c, 16, 0, 1, "T_none"), 0);
	CHECK(c.block == NULL);
	CHECK(msc_alloc(&c, 16) != NULL);
	msc_release(&c);
	CHECK_EQ(live, 0);
	/* a long name is cut */
	CHECK_EQ(msc_init(&c, 16, 1, 0, "0123456789012345678901234567890123456789"), 0);
	CHECK_EQ(strlen(c.name), MSC_NAME_LEN - 1);
	msc_release(&c);
}

static void test_key(void)
{
	void *a, *b, *plain;

	CHECK_EQ(msc_init(&c, 32, 4, 0, "T_key"), 0);
	plain = msc_alloc(&c, 32);		/* ordinary object: key 0, not keyed */
	CHECK(msc_find_key(&c, 0) == NULL);	/* a keyed request for 0 must not get it */
	a = msc_alloc_keyed(&c, 32, 0x1234567800000001ULL);
	CHECK_EQ(msc_item_of(a)->access_count, 1);
	b = msc_alloc_keyed(&c, 32, 0);
	CHECK(b != plain);
	CHECK(msc_find_key(&c, 0x1234567800000001ULL) == a);
	CHECK(msc_find_key(&c, 0) == b);
	CHECK(msc_find_key(&c, 3) == NULL);
	CHECK(msc_alloc_keyed(&c, 31, 5) == NULL);	/* size still checked */
	msc_free(&c, b);
	CHECK(msc_find_key(&c, 0) == NULL);	/* only objects in use */
	/* a freed keyed object comes back as an ordinary one */
	b = msc_alloc(&c, 32);
	CHECK_EQ(msc_item_of(b)->keyed, 0);
	CHECK(msc_find_key(&c, 0) == NULL);
	msc_release(&c);
	CHECK_EQ(live, 0);
}

int main(void)
{
	test_basic();
	test_extend();
	test_config();
	test_key();
	TEST_DONE();
}
