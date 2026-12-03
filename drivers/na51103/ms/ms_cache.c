// SPDX-License-Identifier: GPL-2.0
/*
 * open_ms object caches: lists and counters (see ms_cache.h). The caller
 * holds the cache's lock around every function here except msc_init(),
 * msc_release() and msc_new_item().
 */
#include "ms_cache.h"

static void link_init(struct msc_link *l)
{
	l->next = l;
	l->prev = l;
}

static void link_add_tail(struct msc_link *l, struct msc_link *head)
{
	l->prev = head->prev;
	l->next = head;
	head->prev->next = l;
	head->prev = l;
}

static void link_del(struct msc_link *l)
{
	l->prev->next = l->next;
	l->next->prev = l->prev;
	link_init(l);
}

static int link_empty(const struct msc_link *head)
{
	return head->next == head;
}

#define item_of_link(l) \
	((struct msc_item *)((char *)(l) - offsetof(struct msc_item, link)))

int msc_valid(const struct msc_cache *c)
{
	return c && c->magic == MSC_CACHE_MAGIC;
}

static void item_init(struct msc_cache *c, struct msc_item *it, int on_demand)
{
	it->magic = MSC_ITEM_MAGIC;
	it->cache = c;
	it->on_demand = on_demand;
	it->access_count = 0;
	it->in_use = 0;
	it->keyed = 0;
	it->key = 0;
	link_init(&it->link);
}

int msc_init(struct msc_cache *c, int size, int reserve, int can_extend, const char *name)
{
	size_t block;
	int i;

	if (size <= 0 || reserve < 0)
		return -1;
	memset(c, 0, sizeof(*c));
	c->size = size;
	c->item_size = (int)((sizeof(struct msc_item) + (size_t)size + 7) & ~(size_t)7);
	c->reserve = reserve;
	c->can_extend = can_extend && c->item_size < MSC_NO_EXTEND_SIZE;
	strncpy(c->name, name ? name : "Unknown", MSC_NAME_LEN - 1);
	link_init(&c->ready_list);
	link_init(&c->running_list);
	link_init(&c->node);

	block = (size_t)c->item_size * (size_t)reserve;
	if (block) {
		c->block_big = block > MSC_BIG_BLOCK;
		c->block = c->block_big ? MSC_BIG_ZALLOC(block) : MSC_ZALLOC(block);
		if (!c->block)
			return -1;
	}
	for (i = 0; i < reserve; i++) {
		struct msc_item *it = (struct msc_item *)((char *)c->block + (size_t)i * c->item_size);

		item_init(c, it, 0);
		link_add_tail(&it->link, &c->ready_list);
	}
	c->all = reserve;
	c->ready = reserve;
	c->magic = MSC_CACHE_MAGIC;
	msc_config(c, 90, 20);
	return 0;
}

static int free_list(struct msc_link *head)
{
	int n = 0;

	while (!link_empty(head)) {
		struct msc_item *it = item_of_link(head->next);

		link_del(&it->link);
		it->magic = 0;
		if (it->on_demand)
			MSC_FREE(it);
		n++;
	}
	return n;
}

int msc_release(struct msc_cache *c)
{
	int busy;

	if (!msc_valid(c))
		return -1;
	busy = free_list(&c->running_list);
	free_list(&c->ready_list);
	if (c->block) {
		if (c->block_big)
			MSC_BIG_FREE(c->block);
		else
			MSC_FREE(c->block);
	}
	c->block = NULL;
	c->magic = 0;
	return busy;
}

int msc_config(struct msc_cache *c, int threshold_percent, int extend_percent)
{
	if (threshold_percent < 0 || threshold_percent > 100 ||
	    extend_percent < 0 || extend_percent > 100)
		return -1;
	c->lack = c->reserve * (100 - threshold_percent) / 100;
	if (threshold_percent && c->lack < 1)
		c->lack = 1;
	c->extend = c->reserve * extend_percent / 100;
	if (extend_percent && c->extend < 1)
		c->extend = 1;
	return 0;
}

struct msc_item *msc_new_item(struct msc_cache *c, int atomic)
{
	struct msc_item *it = atomic ? MSC_ZALLOC_ATOMIC((size_t)c->item_size) :
				       MSC_ZALLOC((size_t)c->item_size);

	if (it)
		item_init(c, it, 1);
	return it;
}

void msc_add_ready(struct msc_cache *c, struct msc_item *it)
{
	link_add_tail(&it->link, &c->ready_list);
	c->ready++;
	c->all++;
	c->extended++;
}

void *msc_alloc(struct msc_cache *c, int size)
{
	struct msc_item *it;

	if (!msc_valid(c) || size != c->size)
		return NULL;
	if (!link_empty(&c->ready_list)) {
		it = item_of_link(c->ready_list.next);
		link_del(&it->link);
		c->ready--;
	} else {
		if (!c->can_extend)
			return NULL;
		it = msc_new_item(c, 1);
		if (!it)
			return NULL;
		c->all++;
		c->extended++;
	}
	it->access_count = 0;
	it->key = 0;
	it->keyed = 0;
	it->in_use = 1;
	link_add_tail(&it->link, &c->running_list);
	c->running++;
	if (c->running > c->max_running)
		c->max_running = c->running;
	if (c->can_extend && c->extend && c->ready < c->lack)
		c->extend_pending = 1;
	return msc_data(it);
}

int msc_free(struct msc_cache *c, void *data)
{
	struct msc_item *it;

	if (!msc_valid(c) || !data)
		return -1;
	it = msc_item_of(data);
	/* a double free would corrupt the lists */
	if (it->magic != MSC_ITEM_MAGIC || it->cache != c || !it->in_use)
		return -1;
	it->in_use = 0;
	it->keyed = 0;
	link_del(&it->link);
	c->running--;
	link_add_tail(&it->link, &c->ready_list);
	c->ready++;
	return 0;
}

void *msc_find_key(struct msc_cache *c, unsigned long long key)
{
	struct msc_link *l;

	for (l = c->running_list.next; l != &c->running_list; l = l->next) {
		struct msc_item *it = item_of_link(l);

		if (it->keyed && it->key == key)
			return msc_data(it);
	}
	return NULL;
}

void *msc_alloc_keyed(struct msc_cache *c, int size, unsigned long long key)
{
	void *p = msc_alloc(c, size);
	struct msc_item *it;

	if (!p)
		return NULL;
	it = msc_item_of(p);
	it->key = key;
	it->keyed = 1;
	it->access_count = 1;
	return p;
}
