/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_ms object caches, the part without kernel services: the object
 * lists and counters. ms_main.c adds the lock, the background extension
 * and the exported ms_cache_* API; tests/ms_test.c builds this on the host.
 *
 * An object is a header (struct msc_item) followed by the caller's bytes.
 * The reserve objects come from one block allocated at creation; objects
 * added later (on demand, or by an extension) are allocated one by one and
 * stay in the cache until it is destroyed.
 */
#ifndef MS_CACHE_H
#define MS_CACHE_H

#ifndef HOST_TEST
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/string.h>
#define MSC_ZALLOC_ATOMIC(sz)	kzalloc(sz, GFP_ATOMIC)
#define MSC_ZALLOC(sz)		kzalloc(sz, GFP_KERNEL)
#define MSC_FREE(p)		kfree(p)
#define MSC_BIG_ZALLOC(sz)	vzalloc(sz)
#define MSC_BIG_FREE(p)		vfree(p)
#else
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#define MSC_ZALLOC_ATOMIC(sz)	msc_host_zalloc(sz)
#define MSC_ZALLOC(sz)		msc_host_zalloc(sz)
#define MSC_FREE(p)		free(p)
#define MSC_BIG_ZALLOC(sz)	msc_host_zalloc(sz)
#define MSC_BIG_FREE(p)		free(p)
void *msc_host_zalloc(size_t sz);
#endif

#define MSC_CACHE_MAGIC		0x11117777	/* the vendor's values */
#define MSC_ITEM_MAGIC		0x10700107
#define MSC_NAME_LEN		32
#define MSC_NO_EXTEND_SIZE	(32 * 1024)	/* objects this big never grow the cache */
#define MSC_BIG_BLOCK		(4 * 1024 * 1024)	/* reserve blocks above: vmalloc */

struct msc_link {
	struct msc_link *next, *prev;
};

struct msc_cache;

struct msc_item {
	unsigned int magic;
	struct msc_link link;		/* in ready or running */
	struct msc_cache *cache;
	int on_demand;			/* allocated alone, freed at destroy */
	int access_count;		/* ms_cache_*_with_key */
	int in_use;			/* handed out */
	int keyed;			/* shared under key (ms_cache_*_with_key) */
	unsigned long long key;
	/* object, 8-byte aligned */
} __attribute__((aligned(8)));

struct msc_cache {
	unsigned int magic;
	char name[MSC_NAME_LEN];
	int size;			/* object size asked for */
	int item_size;			/* header + object */
	int reserve;			/* objects in the reserve block */
	int can_extend;
	int all;			/* objects owned */
	int ready;			/* free */
	int running;			/* handed out */
	int max_running;
	int extended;			/* objects added after creation */
	int lack;			/* extend when ready drops below this */
	int extend;			/* objects per extension */
	int extend_pending;		/* an extension is wanted */
	void *block;			/* reserve objects */
	int block_big;
	struct msc_link ready_list;
	struct msc_link running_list;
	struct msc_link node;		/* all caches (ms_main.c) */
};

static inline void *msc_data(struct msc_item *it)
{
	return (char *)it + sizeof(*it);
}

static inline struct msc_item *msc_item_of(void *data)
{
	return (struct msc_item *)((char *)data - sizeof(struct msc_item));
}

/* 0 or -1 (bad size, no memory); c is not linked anywhere yet */
int msc_init(struct msc_cache *c, int size, int reserve, int can_extend, const char *name);
/* frees every object, also those still handed out (their number is returned) */
int msc_release(struct msc_cache *c);
/* the vendor's ms_cache_config(); -1 on a percentage over 100 */
int msc_config(struct msc_cache *c, int threshold_percent, int extend_percent);
/*
 * A free object, or one allocated now (GFP_ATOMIC) if the cache may grow;
 * NULL if size is not the cache's or nothing is left. Sets
 * c->extend_pending when the caller should run msc_extend().
 */
void *msc_alloc(struct msc_cache *c, int size);
/* 0, or -1 if data is not a handed-out object of c */
int msc_free(struct msc_cache *c, void *data);
/*
 * Extension, in two steps so that the allocation can sleep outside the
 * cache lock: msc_new_item() allocates a detached object, msc_add_ready()
 * links it in as free.
 */
struct msc_item *msc_new_item(struct msc_cache *c, int atomic);
void msc_add_ready(struct msc_cache *c, struct msc_item *it);
/* the handed-out keyed object with this key, or NULL */
void *msc_find_key(struct msc_cache *c, unsigned long long key);
/* a new object shared under key, access count 1; NULL as msc_alloc() */
void *msc_alloc_keyed(struct msc_cache *c, int size, unsigned long long key);
int msc_valid(const struct msc_cache *c);

#endif
