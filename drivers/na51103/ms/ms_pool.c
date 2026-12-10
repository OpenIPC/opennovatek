// SPDX-License-Identifier: GPL-2.0
/*
 * open_ms: the buffer-pool half of the vendor ms.ko, the kernel side.
 *
 * The allocator is ms_pool_core.c (host-tested); here: one spinlock
 * around it, the mapping of the pools' physical ranges, the waiters'
 * callbacks (run after the lock is dropped: gs's callback cancels its
 * wait, which takes the lock again), the exported API of the vendor
 * module, the /dev/ms ioctls and the pool files under /proc/videograph.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mm.h>
#include <linux/io.h>
#include <linux/highmem.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <comm/log.h>
#include <kflow_common/ms.h>
#include "ms_pool.h"
#include "ms_int.h"
#include <nvt_abi.h>
#include <nvt_compat.h>

/* /dev/ms: vendor ms.ko v2.57 (AArch32) / v2.63 (AArch64) */
NVT_ABI_SIZE(ms_usr_alloc_info_t, 0x60, 0x78);
NVT_ABI_OFFSET(ms_usr_alloc_info_t, info.addr_pa2, 0x10, 0x20);
NVT_ABI_OFFSET(ms_usr_alloc_info_t, info.alloc_tag, 0x3c, 0x54);
NVT_ABI_SIZE(ms_usr_query_size_t, 0x2c, 0x30);
NVT_ABI_SIZE(ms_user_fixed_pool_layout_t, 0x2c, 0x30);
NVT_ABI_SIZE(ms_user_pool_buf_info_t, 0x28, 0x30);
NVT_ABI_SIZE(ms_user_buf_info_t, 8, 16);
NVT_ABI_SIZE(ms_user_get_pool_layout_t, 0x28, 0x30);
NVT_ABI_VALUE(USR_MS_ALLOC_BUFFER, 0xC0604D01, 0xC0784D01);
NVT_ABI_VALUE(USR_MS_FREE_BUFFER, 0xC0604D02, 0xC0784D02);
NVT_ABI_VALUE(USR_MS_GET_BUFFER_SZ, 0xC02C4D03, 0xC0304D03);
NVT_ABI_VALUE(USR_MS_POOL_LAYOUT, 0xC02C4D04, 0xC0304D04);
NVT_ABI_VALUE(USR_MS_GET_POOL_BUF_INFO, 0xC0284D05, 0xC0304D05);
NVT_ABI_VALUE(USR_MS_GET_POOL_SIZE, 0xC02C4D06, 0xC0304D06);
NVT_ABI_VALUE(USR_MS_GET_POOL_LAYOUT, 0xC0284D07, 0xC0304D07);
NVT_ABI_VALUE(USR_MS_SET_RINGBUF_STATE, 0xC0244D08, 0xC0244D08);

static DEFINE_SPINLOCK(msp_lock);
static DEFINE_MUTEX(msp_cfg);		/* pool creation and destruction (mapping sleeps) */
static struct msp_mgr mgr;

#define ms_err(fmt, ...) do { \
	pr_err("ms: " fmt, ##__VA_ARGS__); \
	printm("MS", "[MS_ERROR_TAG]:" fmt, ##__VA_ARGS__); \
} while (0)
#define ms_dbg(lvl, fmt, ...) do { \
	if (ms_dbg_level >= (lvl)) \
		printm("MS", fmt, ##__VA_ARGS__); \
} while (0)

/* ---- mapping of the pools' ranges ---- */

enum { MAP_LINEAR, MAP_VMAP, MAP_MEMREMAP };

struct msp_map {
	int refs;
	int kind;
	unsigned int pa, size;
	void *va;
	struct list_head node;	/* dead maps, unmapped once the lock is dropped */
};

static struct msp_map *map_pending;	/* handed to the core by map_cb() */
static LIST_HEAD(dead_maps);

static struct msp_map *map_range(unsigned int pa, unsigned int size)
{
	unsigned long first = PFN_DOWN(pa), last = PFN_DOWN(pa + size - 1), pfn;
	struct msp_map *m = kzalloc(sizeof(*m), GFP_KERNEL);
	bool lowmem = true;

	if (!m)
		return NULL;
	m->pa = pa;
	m->size = size;
	INIT_LIST_HEAD(&m->node);
	for (pfn = first; pfn <= last; pfn++)
		if (!pfn_valid(pfn) || PageHighMem(pfn_to_page(pfn))) {
			lowmem = false;
			break;
		}
	if (lowmem) {
		/* kernel RAM (CMA, fmem): already mapped, cached */
		m->kind = MAP_LINEAR;
		m->va = phys_to_virt(pa);
	} else if (pfn_valid(first) && pfn_valid(last)) {
		/* highmem RAM: map the pages */
		unsigned long n = last - first + 1, i;
		struct page **pages = kvmalloc_array(n, sizeof(*pages), GFP_KERNEL);

		if (!pages)
			goto fail;
		for (i = 0; i < n; i++)
			pages[i] = pfn_to_page(first + i);
		m->va = vmap(pages, n, VM_MAP, PAGE_KERNEL);
		kvfree(pages);
		if (!m->va)
			goto fail;
		m->va += pa & ~PAGE_MASK;
		m->kind = MAP_VMAP;
	} else {
		/* memory the kernel does not manage (reserved for the media pools) */
		m->va = memremap(pa, size, MEMREMAP_WB);
		if (!m->va)
			goto fail;
		m->kind = MAP_MEMREMAP;
	}
	m->refs = 1;
	return m;
fail:
	ms_err("cannot map pa(%#x) size(%#x)\n", pa, size);
	kfree(m);
	return NULL;
}

static void unmap_range(struct msp_map *m)
{
	if (m->kind == MAP_VMAP)
		vunmap((void *)((unsigned long)m->va & PAGE_MASK));
	else if (m->kind == MAP_MEMREMAP)
		memunmap(m->va);
	kfree(m);
}

/* called by the core under msp_lock while creating a pool */
static unsigned long map_cb(struct msp_pool *p)
{
	struct msp_map *m = map_pending;

	if (!m)
		return 0;
	m->refs++;
	p->priv = m;
	return (unsigned long)m->va;
}

static void unmap_cb(struct msp_pool *p)
{
	struct msp_map *m = p->priv;

	p->priv = NULL;
	if (m && --m->refs == 0)
		list_add_tail(&m->node, &dead_maps);
}

/* under msp_lock: a buffer detached from pool p keeps p's mapping */
static void *map_get_cb(struct msp_pool *p)
{
	struct msp_map *m = p->priv;

	if (m)
		m->refs++;
	return m;
}

static void reap_work_fn(struct work_struct *w);
static DECLARE_WORK(reap_work, reap_work_fn);

/* under msp_lock, in any context: the last detached buffer of a mapping went */
static void map_put_cb(void *map)
{
	struct msp_map *m = map;

	if (--m->refs == 0) {
		list_add_tail(&m->node, &dead_maps);
		schedule_work(&reap_work);	/* unmapping sleeps */
	}
}

/* after dropping msp_lock: unmap what pool destruction released */
static void reap_maps(void)
{
	struct msp_map *m, *n;
	unsigned long flags;
	LIST_HEAD(list);

	spin_lock_irqsave(&msp_lock, flags);
	list_splice_init(&dead_maps, &list);
	spin_unlock_irqrestore(&msp_lock, flags);
	list_for_each_entry_safe(m, n, &list, node) {
		list_del(&m->node);
		unmap_range(m);
	}
}

static void reap_work_fn(struct work_struct *w)
{
	reap_maps();
}

/* ---- deferred wake-ups (buffers freed by anyone but gs) ---- */

static void wake_work_fn(struct work_struct *w);
static DECLARE_WORK(wake_work, wake_work_fn);

static void run_wake(struct msp_wake *w, struct msp_pool *p)
{
	int ret = w->cb(w->priv, w->size);

	if (ret < 0)
		ms_err("wakeup ret(%d) priv(%p) size(%d)\n", ret, w->priv, w->size);
}

static void wake_work_fn(struct work_struct *work)
{
	int i, again;

	/* one waiter per pool per pass, as many passes as wake someone */
	do {
		again = 0;
		for (i = 0; i < MSP_MAX_DDR; i++) {
			struct msp_link *l;
			unsigned long flags;
			struct msp_wake w;
			int got = 0;

			spin_lock_irqsave(&msp_lock, flags);
			for (l = mgr.ddr[i].pools.next; l != &mgr.ddr[i].pools; l = l->next) {
				struct msp_pool *p = msp_entry(l, struct msp_pool, node);

				if (!msp_list_empty(&p->waiters) && msp_wake_scan(&mgr, p, &w)) {
					got = 1;
					break;
				}
			}
			spin_unlock_irqrestore(&msp_lock, flags);
			if (got) {
				run_wake(&w, NULL);
				again = 1;
			}
		}
	} while (again);
}

/* msp_lock held: does any pool have a waiter (what wake_work_fn() looks for) */
static bool any_waiters(void)
{
	int i;

	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_link *l;

		for (l = mgr.ddr[i].pools.next; l != &mgr.ddr[i].pools; l = l->next)
			if (!msp_list_empty(&msp_entry(l, struct msp_pool, node)->waiters))
				return true;
	}
	return false;
}

/*
 * a buffer of p went back: gs's own frees wake synchronously, others later,
 * and only when some pool has a waiter (a waiter may borrow p's space as
 * its spare or ratio pool): not a kworker woken for every reference a
 * decoder or scaler drops while nobody waits
 */
static void after_free(struct msp_pool *p, unsigned int tag, unsigned long flags)
{
	struct msp_wake w;
	int got = 0;

	if (tag == MS_GS)
		got = msp_wake_scan(&mgr, p, &w);
	else if (any_waiters())
		schedule_work(&wake_work);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (got)
		run_wake(&w, p);
}

/* ---- manager, pools ---- */

int ms_mgr_create(void)
{
	return 0;
}
EXPORT_SYMBOL(ms_mgr_create);

void ms_mgr_destroy(void)
{
}
EXPORT_SYMBOL(ms_mgr_destroy);

void *ms_phy_address(void *va)
{
	return va;
}
EXPORT_SYMBOL(ms_phy_address);

static struct msp_pool *pool_of(ms_pool_t *pool)
{
	return (struct msp_pool *)pool;
}

/* under msp_lock: a pool handle from a caller */
static struct msp_pool *valid_pool(ms_pool_t *pool, const char *fn)
{
	struct msp_pool *p = pool_of(pool);

	if (!p || !msp_pool_valid(&mgr, p)) {
		ms_err("%s: invalid pool(%p)\n", fn, pool);
		return NULL;
	}
	return p;
}

int ms_pool_create(unsigned long ms_pool_point_array[], int pool_nr, ms_pool_attribute_t *attr_array,
		   int flag_array[], unsigned int start_pa)
{
	struct msp_pool *out[16];
	struct msp_map *m;
	unsigned long flags;
	unsigned int total = 0;
	int i, ret;

	if (!ms_pool_point_array || !attr_array || pool_nr <= 0 || pool_nr > 16) {
		ms_err("ms_pool_create: bad arguments (nr %d)\n", pool_nr);
		return -1;
	}
	for (i = 0; i < pool_nr; i++) {
		if (attr_array[i].size > UINT_MAX - total) {
			ms_err("ms_pool_create: pool sizes overflow\n");
			return -1;
		}
		total += attr_array[i].size;
	}
	if (total && start_pa + total - 1 < start_pa) {
		ms_err("ms_pool_create: pa(%#x) size(%#x) past 4 GiB\n", start_pa, total);
		return -1;
	}
	if (!total || attr_array[0].ddr_no < 0 || attr_array[0].ddr_no >= MSP_MAX_DDR) {
		ms_err("Check create pool ddrid(%d) fail\n", attr_array[0].ddr_no);
		return -1;
	}
	if (total & (PAGE_SIZE - 1))
		pr_warn("ms: Init Pool %s size %u (should be page align)\n",
			attr_array[0].name ? attr_array[0].name : "", total);
	mutex_lock(&msp_cfg);
	m = map_range(start_pa, total);
	if (!m) {
		mutex_unlock(&msp_cfg);
		return -1;
	}
	spin_lock_irqsave(&msp_lock, flags);
	map_pending = m;
	ret = msp_pool_create(&mgr, out, pool_nr, attr_array, flag_array, start_pa);
	map_pending = NULL;
	if (--m->refs == 0)
		list_add_tail(&m->node, &dead_maps);	/* not used (failure) */
	spin_unlock_irqrestore(&msp_lock, flags);
	reap_maps();
	mutex_unlock(&msp_cfg);
	if (ret < 0) {
		ms_err("Check pool(%s) range fail: pa(%#x) size(%#x) overlaps or bad attributes\n",
		       attr_array[0].name ? attr_array[0].name : "", start_pa, total);
		return -1;
	}
	for (i = 0; i < pool_nr; i++) {
		ms_pool_point_array[i] = (unsigned long)out[i];
		ms_dbg(1, "Pool(%s) pa(%#x %#x) sz(%dK) ddrid(%d)\n", out[i]->name, start_pa,
		       start_pa + total, total >> 10, attr_array[i].ddr_no);
	}
	ms_proc_pools_changed();
	return 0;
}
EXPORT_SYMBOL(ms_pool_create);

int ms_pool_destroy(ms_pool_t **pool)
{
	unsigned long flags;
	int ret = -1;

	if (!pool)
		return -1;
	if (!*pool)
		return 0;
	mutex_lock(&msp_cfg);
	spin_lock_irqsave(&msp_lock, flags);
	if (valid_pool(*pool, __func__)) {
		struct msp_pool *p = pool_of(*pool);

		if (!msp_list_empty(&p->used))
			ms_dbg(1, "pool(%s): buffers still in use are detached\n", p->name);
		ret = msp_pool_destroy(&mgr, p);
	}
	spin_unlock_irqrestore(&msp_lock, flags);
	reap_maps();
	mutex_unlock(&msp_cfg);
	if (!ret) {
		*pool = NULL;
		ms_proc_pools_changed();
	}
	return ret;
}
EXPORT_SYMBOL(ms_pool_destroy);

void ms_notify_fromGs(ms_pool_t *ms_pool, int ver)
{
	unsigned long flags;
	struct msp_pool *p;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p) {
		msp_notify_from_gs(p, ver);
		ms_dbg(1, "NOTIFY pool(%s) flag(%d) ms_ver(%d) gs_ver(%d) can_from_free(%s)\n",
		       p->name, p->flags & MSP_FLAG_CANFROM_FREE_POOL, ver, p->gs_ver,
		       p->can_from_spare ? "always" : "disabled");
	}
	spin_unlock_irqrestore(&msp_lock, flags);
}
EXPORT_SYMBOL(ms_notify_fromGs);

/* ---- layouts ---- */

static int fixed_layout_change(ms_hybrid_pool_info_t arr[], int nr, int ver, bool clear)
{
	ms_fixed_buf_des_t *des;
	struct msp_pool *p = NULL;
	unsigned long flags;
	int i, n = 0, user = 0, ret;

	if (!arr || nr <= 0)
		return -1;
	des = kcalloc(MSP_MAX_SUBPOOL + 1, sizeof(*des), GFP_KERNEL);
	if (!des)
		return -1;
	/* the descriptors of every entry (all the same pool, a hybrid one) in one list */
	for (i = 0; i < nr; i++) {
		ms_fixed_pool_layout_t *l = arr[i].layout_attr;
		int k;

		if (!l || !l->fbds)
			continue;
		if (l->user_layout == 1)
			user = 1;
		for (k = 0; l->fbds[k].size && l->fbds[k].nr; k++) {
			if (n == MSP_MAX_SUBPOOL) {
				ms_err("layout of pool has more than %d sizes\n", MSP_MAX_SUBPOOL);
				kfree(des);
				return -1;
			}
			des[n++] = l->fbds[k];
		}
	}
	spin_lock_irqsave(&msp_lock, flags);
	for (i = 0; i < nr; i++) {
		struct msp_pool *q = valid_pool(arr[i].layout_pool, __func__);

		if (!q) {
			ret = -1;
			goto out;
		}
		if (p && q->ddr != p->ddr) {
			ms_err("pool(%s) in ddr ch(%d) must in same ddr ch(%d)\n", q->name, q->ddr,
			       p->ddr);
			ret = -1;
			goto out;
		}
		if (!p)
			p = q;
	}
	if (p->type != MS_FIXED_BUF) {
		ms_err("Check layout pool type fail\n");
		ret = -1;
		goto out;
	}
	if (clear) {
		/* sizes only: the vendor drops the ranges here */
		for (i = 0; i < n; i++)
			des[i].range = 0;
		ret = msp_fixed_layout_clear(p, des, ver, user);
	} else {
		ret = msp_fixed_layout(p, des, ver, user);
		if (ret < 0)
			ms_err("Layout Fail pool(%s) pool_range(%#x-%#x)\n", p->name, p->pa,
			       p->pa + p->size - 1);
		else if (ret > 0)
			pr_warn("ms: pool(%s) layout over size, buffer counts reduced\n", p->name);
	}
out:
	spin_unlock_irqrestore(&msp_lock, flags);
	kfree(des);
	if (ret >= 0 && !clear)
		schedule_work(&wake_work);	/* new buffers: waiters may go */
	return ret < 0 ? -1 : 0;
}

int ms_fixed_pool_layout_change(ms_hybrid_pool_info_t ms_pool_array[], int ms_pool_nr, int ver)
{
	return fixed_layout_change(ms_pool_array, ms_pool_nr, ver, false);
}
EXPORT_SYMBOL(ms_fixed_pool_layout_change);

int ms_clear_fixed_pool_layout(ms_hybrid_pool_info_t ms_pool_array[], int ms_pool_nr, int ver)
{
	return fixed_layout_change(ms_pool_array, ms_pool_nr, ver, true);
}
EXPORT_SYMBOL(ms_clear_fixed_pool_layout);

int ms_varlen_pool_layout_change(ms_pool_t *pool, const ms_varlen_pool_layout_t *layout, int ver)
{
	unsigned long flags;
	struct msp_pool *p;
	int ret = -1;

	if (!layout || !layout->vbds) {
		ms_err("ms_varlen_pool_layout_change: NULL layout\n");
		return -1;
	}
	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(pool, __func__);
	if (p)
		ret = msp_varlen_layout(p, layout->vbds, ver);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0)
		ms_err("varlen_pool_layout_change fail\n");
	return ret < 0 ? -1 : 0;
}
EXPORT_SYMBOL(ms_varlen_pool_layout_change);

int ms_clear_varlen_pool_layout(ms_pool_t *ms_pool, const ms_varlen_pool_layout_t *layout,
				int ver)
{
	unsigned long flags;
	struct msp_pool *p;
	int ret = -1;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p)
		ret = msp_varlen_layout_clear(p, layout ? layout->vbds : NULL, ver);
	spin_unlock_irqrestore(&msp_lock, flags);
	return ret < 0 ? -1 : 0;
}
EXPORT_SYMBOL(ms_clear_varlen_pool_layout);

/* ---- fixed buffers ---- */

void *ms_fixed_buf_alloc_ver(ms_pool_t *pool, unsigned int size, const user_token_t user,
			     char *name, enum MS_TAG alloc_tag, unsigned int alloc_fd, int ver)
{
	unsigned long flags;
	struct msp_pool *p;
	struct msp_buf *b = NULL;

	if (!size) {
		ms_err("Check alloc size fail(%u)\n", size);
		return NULL;
	}
	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(pool, __func__);
	if (p && p->type != MS_FIXED_BUF) {
		ms_err("Check fixed pool type(0x%x) fail\n", p->type);
		p = NULL;
	}
	if (p)
		b = msp_fixed_alloc(p, size, user, name, alloc_tag, alloc_fd, ver, 1);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (p)
		ms_dbg(1, "ALLOC(fixed): %s user(%-6d:%-3d) sz(%u) %s pa(%#x)\n", p->name,
		       (int)(user >> 32), (int)(unsigned int)user, size, b ? "OK" : "FAIL",
		       b ? b->pa : 0);
	return b;
}
EXPORT_SYMBOL(ms_fixed_buf_alloc_ver);

void *ms_fixed_buf_alloc(ms_pool_t *pool, unsigned int size, const user_token_t user, char *name,
			 enum MS_TAG alloc_tag, unsigned int alloc_fd)
{
	unsigned long flags;
	struct msp_pool *p = pool_of(pool);
	int ver = 0;

	/* without the job's version: as if it ran the pool's current layout */
	spin_lock_irqsave(&msp_lock, flags);
	if (msp_pool_valid(&mgr, p))
		ver = p->gs_ver;
	spin_unlock_irqrestore(&msp_lock, flags);
	return ms_fixed_buf_alloc_ver(pool, size, user, name, alloc_tag, alloc_fd, ver);
}
EXPORT_SYMBOL(ms_fixed_buf_alloc);

int ms_buf_free(void *buf, enum MS_TAG free_tag)
{
	struct msp_buf *b = buf;
	struct msp_pool *p;
	unsigned long flags;
	int ret, freed;

	if (!b)
		return -1;
	spin_lock_irqsave(&msp_lock, flags);
	if (!msp_buf_valid(&mgr, b) || (b->pool && !msp_pool_valid(&mgr, b->pool))) {
		spin_unlock_irqrestore(&msp_lock, flags);
		ms_err("ms_buf_free: invalid buffer(%p) caller(%#x)\n", buf, free_tag);
		return -1;
	}
	p = b->pool;
	ret = msp_buf_free(&mgr, b, free_tag, &freed);
	if (ret == -2)
		ms_err("ms_buf_free: buffer(%p) is free already, caller(%#x)\n", buf, free_tag);
	else if (ret < 0)
		ms_err("ms_buf_free: pool(%s) buffer(%p) not held by caller(%#x)\n",
		       p ? p->name : "-", buf, free_tag);
	if (freed && p)
		after_free(p, free_tag, flags);
	else
		spin_unlock_irqrestore(&msp_lock, flags);
	return ret;
}
EXPORT_SYMBOL(ms_buf_free);

int ms_reserve_buffer(void *buf, enum MS_TAG caller, unsigned int ddr_id, unsigned int fd)
{
	unsigned int pa = (unsigned int)(unsigned long)buf;
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&msp_lock, flags);
	ret = msp_reserve(&mgr, pa, caller, ddr_id, fd);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0)
		ms_err("Reserve pa(%#x) ddr%u to caller(0x%x) fd(%#x) fail (%d)\n", pa, ddr_id,
		       caller, fd, ret);
	return ret;	/* the new reference count */
}
EXPORT_SYMBOL(ms_reserve_buffer);

int ms_release_buffer(void *buf, enum MS_TAG caller, unsigned int ddr_id)
{
	unsigned int pa = (unsigned int)(unsigned long)buf;
	struct msp_pool *p = NULL;
	unsigned long flags;
	int ret, freed;

	spin_lock_irqsave(&msp_lock, flags);
	ret = msp_release(&mgr, pa, caller, ddr_id, &freed, &p);
	if (ret < 0)
		ms_err("ms_release_buffer:pa(%#x),call(%#x),ret(%d) fail\n", pa, caller, ret);
	if (freed && p)
		after_free(p, caller, flags);
	else
		spin_unlock_irqrestore(&msp_lock, flags);
	return ret;
}
EXPORT_SYMBOL(ms_release_buffer);

/* ---- waiting for a fixed buffer ---- */

int ms_fixed_buf_start_to_wait(ms_pool_t *ms_pool[], unsigned int size[], void *priv,
			       const user_token_t user, void *cb)
{
	struct msp_pool *pools[2];
	unsigned int sz[2];
	unsigned long flags;
	int ret = -1;

	if (!ms_pool || !size || !cb || !priv) {
		ms_err("Check waitting buf cb(%p) priv(%p) fail\n", cb, priv);
		return -1;
	}
	spin_lock_irqsave(&msp_lock, flags);
	pools[0] = valid_pool(ms_pool[0], __func__);
	pools[1] = ms_pool[1] ? valid_pool(ms_pool[1], __func__) : NULL;
	sz[0] = size[0];
	sz[1] = pools[1] ? size[1] : 0;
	if (pools[0] && (pools[1] || !ms_pool[1]))
		ret = msp_wait(pools, sz, priv, user, (int (*)(void *, int))cb);
	/* something may have been freed meanwhile: look at once */
	if (!ret)
		schedule_work(&wake_work);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret == -1 && pools[0])
		ms_dbg(1, "Can't find sz(%u),pool(%s),can_from_free(%d)\n", size[0],
		       pools[0]->name, pools[0]->can_from_spare);
	return ret;
}
EXPORT_SYMBOL(ms_fixed_buf_start_to_wait);

int ms_two_fixed_buf_cancel_wait(ms_pool_t *ms_pool, ms_pool_t *sub_ms_pool,
				 const user_token_t user)
{
	unsigned long flags;
	struct msp_pool *p, *s = NULL;
	int ret = -1;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (sub_ms_pool)
		s = valid_pool(sub_ms_pool, __func__);
	if (p)
		ret = msp_cancel_wait(p, s, user);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0 && p)
		ms_dbg(1, "pool(%s) no user(%-6d:%-3d) wait\n", p->name, (int)(user >> 32),
		       (int)(unsigned int)user);
	return ret;
}
EXPORT_SYMBOL(ms_two_fixed_buf_cancel_wait);

unsigned int ms_fixed_buf_query_wait(ms_pool_t *ms_pool)
{
	unsigned long flags;
	struct msp_pool *p;
	unsigned int ret = 0;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p)
		ret = msp_query_wait(p);
	spin_unlock_irqrestore(&msp_lock, flags);
	return ret;
}
EXPORT_SYMBOL(ms_fixed_buf_query_wait);

/* ---- queries ---- */

ms_check_result_t ms_get_fixed_buf_nr(ms_pool_t *ms_pool[], unsigned int size[],
				      unsigned int *pool_nr[], const user_token_t user, char *name)
{
	struct msp_pool *pools[2] = { NULL, NULL };
	unsigned long flags;
	int i, ret = 0;

	if (!ms_pool || !size)
		return 0;
	spin_lock_irqsave(&msp_lock, flags);
	for (i = 0; i < 2; i++)
		if (ms_pool[i])
			pools[i] = valid_pool(ms_pool[i], __func__);
	if (pools[0] || pools[1])
		ret = msp_fixed_nr(pools, size, pool_nr);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret != 1 && pools[0])
		ms_dbg(1, "pool(%s) user(%-6d:%-3d) sz(%u) has no buf (%d)\n", pools[0]->name,
		       (int)(user >> 32), (int)(unsigned int)user, size[0], ret);
	return ret;
}
EXPORT_SYMBOL(ms_get_fixed_buf_nr);

/* as the vendor's: only whether there is a pool to allocate from */
ms_check_result_t ms_check_fixed_buf(ms_pool_t *ms_pool[], unsigned int size[],
				     const user_token_t user, char *name)
{
	unsigned long flags;
	int ok;

	if (!ms_pool || !ms_pool[0])
		return MS_LARGE_FAIL;
	spin_lock_irqsave(&msp_lock, flags);
	ok = msp_pool_valid(&mgr, pool_of(ms_pool[0]));
	spin_unlock_irqrestore(&msp_lock, flags);
	return ok ? MS_OK : MS_LARGE_FAIL;
}
EXPORT_SYMBOL(ms_check_fixed_buf);

/* the vendor only logs (when debugging) gs buffers of jobs long gone; always 0 */
int ms_check_job_buf_id(ms_pool_t *ms_pool, unsigned int max_bid, unsigned int min_bid)
{
	unsigned long flags;
	struct msp_pool *p;
	int n = 0;

	if (!ms_dbg_level)
		return 0;
	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p && (p->flags & 0x10))	/* FLAG_PASS_CHECK_BID */
		n = msp_check_job_buf_id(p, max_bid, min_bid);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (n)
		ms_err("pool(%p) has %d gs buffers of jobs before bid %u\n", ms_pool, n, min_bid);
	return 0;
}
EXPORT_SYMBOL(ms_check_job_buf_id);

int ms_get_fixed_pool_usage_in_order(ms_pool_t *ms_pool, int *count, fragment_t *fragment_ary)
{
	unsigned long flags;
	struct msp_pool *p;
	int ret = -1;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p)
		ret = msp_usage_in_order(p, count, fragment_ary);
	spin_unlock_irqrestore(&msp_lock, flags);
	return ret;
}
EXPORT_SYMBOL(ms_get_fixed_pool_usage_in_order);

unsigned int ms_get_alloc_fixedbuf_cnt_by_fd(ms_pool_t *ms_pool, unsigned int size,
					     unsigned int alloc_fd)
{
	unsigned long flags;
	struct msp_pool *p;
	unsigned int ret = 0;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p)
		ret = msp_alloc_cnt_by_fd(p, size, alloc_fd);
	spin_unlock_irqrestore(&msp_lock, flags);
	return ret;
}
EXPORT_SYMBOL(ms_get_alloc_fixedbuf_cnt_by_fd);

unsigned int ms_get_fixedpool_unused_size(ms_pool_t *ms_pool)
{
	unsigned long flags;
	struct msp_pool *p;
	unsigned int ret = 0;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p)
		ret = msp_unused_size(p);
	spin_unlock_irqrestore(&msp_lock, flags);
	return ret;
}
EXPORT_SYMBOL(ms_get_fixedpool_unused_size);

/* ---- variable buffers ---- */

void *ms_varlen_buf_alloc(ms_pool_t *ms_pool, unsigned int slot_id, unsigned int size,
			  unsigned char *need_realloc, const user_token_t user, int can_from_free,
			  enum MS_TAG alloc_tag)
{
	unsigned long flags;
	struct msp_pool *p;
	struct msp_buf *b = NULL;

	if (!size) {
		ms_err("Check alloc size fail, size(%u)\n", size);
		return NULL;
	}
	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p && p->type != MS_VARLEN_BUF) {
		ms_err("Error varlen pool type(0x%x)\n", p->type);
		p = NULL;
	}
	if (p)
		b = msp_varlen_alloc(p, slot_id, size, need_realloc, user, can_from_free,
				     alloc_tag);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (p)
		ms_dbg(1, "ALLOC(var): %s user(%-6d:%-3d) slot(0x%x) sz(%u) %s\n", p->name,
		       (int)(user >> 32), (int)(unsigned int)user, slot_id, size,
		       b ? "OK" : "FAIL");
	return b;
}
EXPORT_SYMBOL(ms_varlen_buf_alloc);

int ms_varlen_buf_complete_sz(ms_pool_t *pool, unsigned int slot_id, void *buf,
			      const unsigned int complete_sz[2])
{
	unsigned long flags;
	struct msp_pool *p;
	int ret = -1;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(pool, __func__);
	if (p && buf && msp_buf_valid(&mgr, buf))
		ret = msp_varlen_complete(p, slot_id, buf, complete_sz);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0)
		ms_err("check param pool(%p),buf(%p),sz(%u) fail\n", pool, buf,
		       complete_sz ? complete_sz[0] : 0);
	return ret;
}
EXPORT_SYMBOL(ms_varlen_buf_complete_sz);

/* ms.h's form: used_size bytes over the buffer's fragments in order */
int ms_varlen_buf_complete(ms_pool_t *pool, unsigned int slot_id, void *buf,
			   unsigned int used_size)
{
	struct msp_buf *b = buf;
	unsigned int sz[2] = { used_size, 0 };
	unsigned long flags;

	spin_lock_irqsave(&msp_lock, flags);
	if (b && msp_buf_valid(&mgr, b) && b->end2) {
		unsigned int f0 = b->end - b->begin + 1;

		if (used_size > f0) {
			sz[0] = f0;
			sz[1] = used_size - f0;
		}
	}
	spin_unlock_irqrestore(&msp_lock, flags);
	return ms_varlen_buf_complete_sz(pool, slot_id, buf, sz);
}
EXPORT_SYMBOL(ms_varlen_buf_complete);

int ms_varlen_get_usedbuf_counter(ms_pool_t *ms_pool, unsigned int slot_id)
{
	unsigned long flags;
	struct msp_pool *p;
	int ret = -1;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p)
		ret = msp_varlen_used_counter(p, slot_id);
	spin_unlock_irqrestore(&msp_lock, flags);
	return ret;
}
EXPORT_SYMBOL(ms_varlen_get_usedbuf_counter);

int ms_set_varlen_pool_ringbuf_state(ms_pool_t *ms_pool, int state)
{
	unsigned long flags;
	struct msp_pool *p;
	int ret = -1;

	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	if (p && p->type == MS_VARLEN_BUF) {
		p->ring_state = state == 1;
		ret = 0;
		ms_dbg(1, "set pool(%s) 2-fragment buf enable(%d)\n", p->name, p->ring_state);
	} else if (p) {
		ret = -2;
	}
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0)
		ms_err("ms_set_varlen_pool_ringbuf_state:pool(%p) fail!\n", ms_pool);
	return ret;
}
EXPORT_SYMBOL(ms_set_varlen_pool_ringbuf_state);

/* vpd hands a variable buffer's header (from the job's buffer info) */
int ms_reserve_varlen_buffer(void *buf, enum MS_TAG caller)
{
	unsigned long flags;
	int ret = -1;

	spin_lock_irqsave(&msp_lock, flags);
	if (buf && msp_buf_valid(&mgr, buf))
		ret = msp_reserve_varlen(buf, caller);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0)
		ms_err("RESERVE(var): buf(%p) caller(%#x) fail\n", buf, caller);
	return ret;
}
EXPORT_SYMBOL(ms_reserve_varlen_buffer);

/* vpd hands the buffer's physical address (fragment 0) here, not the header */
int ms_release_varlen_buffer(void *buf, enum MS_TAG caller)
{
	unsigned int pa = (unsigned int)(unsigned long)buf;
	struct msp_pool *p = NULL;
	unsigned long flags;
	int ret, freed = 0;

	spin_lock_irqsave(&msp_lock, flags);
	ret = msp_release_varlen(&mgr, pa, caller, &freed, &p);
	if (freed && p)
		after_free(p, caller, flags);
	else
		spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0)
		ms_err("RELEASE(varlen): buf(%#x) caller(%#x) fail\n", pa, caller);
	return ret;
}
EXPORT_SYMBOL(ms_release_varlen_buffer);

/* ---- buffer information ---- */

/* the vendor's prototype has a fragment index; ms.h's has none: index 0 */
unsigned int ms_get_buf_pa_idx(void *header, unsigned int index)
{
	struct msp_buf *b = header;

	if (!b || !msp_buf_valid(&mgr, b)) {
		ms_err("Check header is NULL\n");
		return 0;
	}
	return index == 1 && b->magic == MSP_VARLEN_MAGIC ? b->pa2 : b->pa;
}
EXPORT_SYMBOL(ms_get_buf_pa_idx);

unsigned long ms_get_buf_va_idx(void *header, unsigned int index)
{
	struct msp_buf *b = header;

	if (!b || !msp_buf_valid(&mgr, b)) {
		ms_err("Check header is NULL\n");
		return 0;
	}
	return index == 1 && b->magic == MSP_VARLEN_MAGIC ? b->va2 : b->va;
}
EXPORT_SYMBOL(ms_get_buf_va_idx);

unsigned int ms_get_buf_pa(void *header)
{
	return ms_get_buf_pa_idx(header, 0);
}
EXPORT_SYMBOL(ms_get_buf_pa);

unsigned long ms_get_buf_va(void *header)
{
	return ms_get_buf_va_idx(header, 0);
}
EXPORT_SYMBOL(ms_get_buf_va);

unsigned int ms_get_ddr_id(void *header)
{
	struct msp_buf *b = header;

	if (!b || !msp_buf_valid(&mgr, b)) {
		ms_err("Check header is NULL\n");
		return (unsigned int)-1;
	}
	return b->ddr;
}
EXPORT_SYMBOL(ms_get_ddr_id);

int ms_get_varbuf_size(void *header, unsigned int index)
{
	struct msp_buf *b = header;

	if (!b || index > 1) {
		ms_err("Check input error\n");
		return -1;
	}
	if (!msp_buf_valid(&mgr, b) || b->magic != MSP_VARLEN_MAGIC) {
		ms_err("Check header type fail\n");
		return -1;
	}
	return index ? b->size2 : b->size;
}
EXPORT_SYMBOL(ms_get_varbuf_size);

void ms_get_pool_size(ms_pool_t *ms_pool, unsigned int *pool_size)
{
	unsigned long flags;
	struct msp_pool *p;

	if (!pool_size) {
		ms_err("Check ms_pool(%p), pool_size(%p),param fail\n", ms_pool, pool_size);
		return;
	}
	spin_lock_irqsave(&msp_lock, flags);
	p = valid_pool(ms_pool, __func__);
	*pool_size = p ? p->size : 0;
	spin_unlock_irqrestore(&msp_lock, flags);
}
EXPORT_SYMBOL(ms_get_pool_size);

/* ---- /proc ---- */

/*
 * The core prints into a page-sized buffer under the lock (it may not
 * sleep there); the seq_file gets the text afterwards.
 */
struct pbuf {
	char *buf;
	size_t len, size;
};

static void pbuf_printf(void *ctx, const char *fmt, ...)
{
	struct pbuf *b = ctx;
	va_list ap;
	int n;

	if (b->len >= b->size)
		return;
	va_start(ap, fmt);
	n = vsnprintf(b->buf + b->len, b->size - b->len, fmt, ap);
	va_end(ap);
	b->len = min(b->size, b->len + (size_t)n);
}

#define PROC_BUF_SIZE	(64 * 1024)

/* run show() under the lock into a buffer, then hand it to the seq_file */
static int show_locked(struct seq_file *m, void (*show)(void *arg, struct msp_out *o), void *arg)
{
	struct pbuf b = { NULL, 0, PROC_BUF_SIZE };
	struct msp_out o = { pbuf_printf, &b };
	unsigned long flags;

	b.buf = vmalloc(b.size);
	if (!b.buf)
		return -ENOMEM;
	spin_lock_irqsave(&msp_lock, flags);
	show(arg, &o);
	spin_unlock_irqrestore(&msp_lock, flags);
	seq_write(m, b.buf, b.len);
	vfree(b.buf);
	return 0;
}

struct pool_file {
	struct list_head node;
	char name[MSP_NAME_LEN];
	int ddr, type;
};

static LIST_HEAD(pool_files);
static struct proc_dir_entry *dir_fixed, *dir_varlen, *dir_ms;

static void show_pool_file(void *arg, struct msp_out *o)
{
	struct pool_file *f = arg;
	struct msp_pool *p = msp_pool_by_name(&mgr, f->name, f->ddr);

	if (!p || p->type != f->type)
		o->printf(o->ctx, "Pool(%s) doesn't create\n", f->name);
	else if (p->type == MS_FIXED_BUF)
		msp_show_fixed(p, o);
	else
		msp_show_varlen(p, o);
}

static int pool_file_show(struct seq_file *m, void *v)
{
	return show_locked(m, show_pool_file, m->private);
}

static int pool_file_open(struct inode *inode, struct file *file)
{
	return single_open(file, pool_file_show, PDE_DATA(inode));
}

static const struct proc_ops pool_file_fops = {
	.proc_open = pool_file_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static void drop_pool_files(void)
{
	struct pool_file *f, *n;

	list_for_each_entry_safe(f, n, &pool_files, node) {
		remove_proc_entry(f->name, f->type == MS_FIXED_BUF ? dir_fixed : dir_varlen);
		list_del(&f->node);
		kfree(f);
	}
}

/* one file per pool under fixed/ or varlen/, rebuilt when pools come and go */
void ms_proc_pools_changed(void)
{
	struct pool_file *f;
	unsigned long flags;
	LIST_HEAD(list);
	int i;

	if (!dir_fixed || !dir_varlen)
		return;
	mutex_lock(&msp_cfg);
	drop_pool_files();
	spin_lock_irqsave(&msp_lock, flags);
	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_link *l;

		for (l = mgr.ddr[i].pools.next; l != &mgr.ddr[i].pools; l = l->next) {
			struct msp_pool *p = msp_entry(l, struct msp_pool, node);

			f = kzalloc(sizeof(*f), GFP_ATOMIC);
			if (!f)
				break;
			strscpy(f->name, p->name, sizeof(f->name));
			f->ddr = p->ddr;
			f->type = p->type;
			list_add_tail(&f->node, &list);
		}
	}
	spin_unlock_irqrestore(&msp_lock, flags);
	list_for_each_entry(f, &list, node)
		proc_create_data(f->name, 0444, f->type == MS_FIXED_BUF ? dir_fixed : dir_varlen,
				 &pool_file_fops, f);
	list_splice_tail(&list, &pool_files);
	mutex_unlock(&msp_cfg);
}

static void show_max_used(void *arg, struct msp_out *o)
{
	msp_show_max_used(&mgr, o);
}

static void show_fixed_count(void *arg, struct msp_out *o)
{
	msp_show_fixed_count(&mgr, o);
}

static void show_user_bufs(void *arg, struct msp_out *o)
{
	msp_show_user_bufs(&mgr, o);
}

#define SIMPLE_PROC(name, fn) \
static int name##_show(struct seq_file *m, void *v) \
{ \
	return show_locked(m, fn, NULL); \
} \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, name##_show, NULL); \
}

SIMPLE_PROC(max_used, show_max_used)
static int count_period = 10;	/* seconds sampled by a read of fixed_pool_count */

/* restart the statistics, let them gather for count_period seconds, show them */
static int fixed_count_show(struct seq_file *m, void *v)
{
	unsigned long flags;

	spin_lock_irqsave(&msp_lock, flags);
	msp_count_reset(&mgr);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (count_period > 0 && msleep_interruptible(count_period * 1000))
		return -EINTR;
	return show_locked(m, show_fixed_count, NULL);
}

static int fixed_count_open(struct inode *inode, struct file *file)
{
	return single_open(file, fixed_count_show, NULL);
}

SIMPLE_PROC(user_bufs, show_user_bufs)

static const struct proc_ops max_used_fops = {
	.proc_open = max_used_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static ssize_t fixed_count_write(struct file *file, const char __user *ubuf, size_t len,
				 loff_t *off)
{
	int v, ret = kstrtoint_from_user(ubuf, len, 0, &v);

	if (ret)
		return ret;
	if (v < 0 || v > 99)
		return -EINVAL;	/* the vendor takes two digits at most */
	count_period = v;
	pr_info("Set count fixed free buf period to  %d sec\n", v);
	return len;
}

static const struct proc_ops fixed_count_fops = {
	.proc_open = fixed_count_open,
	.proc_read = seq_read,
	.proc_write = fixed_count_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops user_bufs_fops = {
	.proc_open = user_bufs_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

int ms_pool_init(struct proc_dir_entry *ms_dir, struct proc_dir_entry *fixed,
		 struct proc_dir_entry *varlen)
{
	msp_mgr_init(&mgr);
	mgr.map = map_cb;
	mgr.unmap = unmap_cb;
	mgr.map_get = map_get_cb;
	mgr.map_put = map_put_cb;
	dir_ms = ms_dir;
	dir_fixed = fixed;
	dir_varlen = varlen;
	if (!proc_create("fixed_pool_count", 0644, ms_dir, &fixed_count_fops) ||
	    !proc_create("pool_max_used_sz", 0444, ms_dir, &max_used_fops) ||
	    !proc_create("videograph/user_buf_info", 0444, NULL, &user_bufs_fops)) {
		remove_proc_entry("videograph/user_buf_info", NULL);
		return -ENOMEM;
	}
	return 0;
}

void ms_pool_exit(void)
{
	unsigned long flags;

	cancel_work_sync(&wake_work);
	mutex_lock(&msp_cfg);
	drop_pool_files();
	mutex_unlock(&msp_cfg);
	remove_proc_entry("videograph/user_buf_info", NULL);
	spin_lock_irqsave(&msp_lock, flags);
	if (!msp_list_empty(&mgr.ddr[0].pools) || !msp_list_empty(&mgr.ddr[1].pools))
		pr_warn("ms: pools not destroyed by their users\n");
	msp_mgr_release(&mgr);
	spin_unlock_irqrestore(&msp_lock, flags);
	cancel_work_sync(&reap_work);
	reap_maps();
}

/* ---- user buffers, vpd's clean-up ---- */

unsigned long ms_user_pa_to_va(unsigned int user_pa, unsigned int ddrid)
{
	unsigned long flags, va;

	spin_lock_irqsave(&msp_lock, flags);
	va = msp_pa_to_va(&mgr, user_pa, ddrid);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (!va)
		ms_dbg(1, "user_pa=%#x is not in ms ddr%u pool\n", user_pa, ddrid);
	return va;
}
EXPORT_SYMBOL(ms_user_pa_to_va);

/* 0 if a fixed pool of the DDR covers paddr (a buffer need not be there) */
int ms_check_user_buffer(void *paddr, int ddr_id)
{
	unsigned int pa = (unsigned int)(unsigned long)paddr;
	unsigned long flags;
	int ok;

	spin_lock_irqsave(&msp_lock, flags);
	ok = msp_fixed_pool_by_pa(&mgr, pa, ddr_id) != NULL;
	spin_unlock_irqrestore(&msp_lock, flags);
	if (!ok)
		ms_dbg(1, "ms_check_user_buffer:get pool by pa(%#x) ddr_id(%d) fail\n", pa, ddr_id);
	return ok ? 0 : -1;
}
EXPORT_SYMBOL(ms_check_user_buffer);

static int clear_lib(struct msp_pool *p)
{
	struct msp_pool *wake;
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&msp_lock, flags);
	ret = msp_clear_lib_blk(&mgr, p, &wake);
	if (wake)
		after_free(wake, MS_LIB, flags);
	else
		spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0)
		ms_err("ms_buf_free of a user buffer failed\n");
	return ret;
}

/* vpd: free every buffer the application got with get_blk (MS_LIB); arg unused */
int ms_clear_all_blk(unsigned long arg)
{
	return clear_lib(NULL);
}
EXPORT_SYMBOL(ms_clear_all_blk);

int ms_clear_pool_blk(char *pool_name, int ddr_id)
{
	unsigned long flags;
	struct msp_pool *p;

	spin_lock_irqsave(&msp_lock, flags);
	p = msp_pool_by_name(&mgr, pool_name, ddr_id);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (!p) {
		ms_err("ms_clear_pool_blk:get pool by name(%s) ddr_id(%d) fail\n",
		       pool_name ? pool_name : "", ddr_id);
		return -2;
	}
	return clear_lib(p);
}
EXPORT_SYMBOL(ms_clear_pool_blk);

int ms_query_reserve_buf_fd(int fd_arry_nr, unsigned int *fd_result)
{
	unsigned long flags;
	int n;

	spin_lock_irqsave(&msp_lock, flags);
	n = msp_query_reserve_fd(&mgr, NULL, fd_arry_nr, fd_result);
	spin_unlock_irqrestore(&msp_lock, flags);
	return n;
}
EXPORT_SYMBOL(ms_query_reserve_buf_fd);

int ms_query_reserve_buf_fd_by_pool(int fd_arry_nr, unsigned int *fd_result, char *pool_name,
				    unsigned int ddr_id)
{
	unsigned long flags;
	struct msp_pool *p;
	int n = -1;

	if (ddr_id >= MSP_MAX_DDR) {
		ms_err("Check ddrid(%u) fail\n", ddr_id);
		return -1;
	}
	spin_lock_irqsave(&msp_lock, flags);
	p = msp_pool_by_name(&mgr, pool_name, ddr_id);
	if (p)
		n = msp_query_reserve_fd(&mgr, p, fd_arry_nr, fd_result);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (!p)
		ms_err("Not find pool(%s) ddrid(%u)\n", pool_name ? pool_name : "", ddr_id);
	return n;
}
EXPORT_SYMBOL(ms_query_reserve_buf_fd_by_pool);

/* arg: a user pointer to ms_usr_query_size_t; the pool's total size into free_size */
static int pool_size_ioctl(void __user *u, bool c);

int ms_ioctl_user_get_pool_size(unsigned long arg)
{
	return pool_size_ioctl((void __user *)arg, false);
}
EXPORT_SYMBOL(ms_ioctl_user_get_pool_size);

static int query_in(ms_usr_query_size_t *q, const void __user *u, bool c);
static int query_put_free(void __user *u, unsigned int v, bool c);

static int pool_size_ioctl(void __user *u, bool c)
{
	ms_usr_query_size_t q;
	unsigned long flags;
	struct msp_pool *p;

	if (query_in(&q, u, c))
		return -EFAULT;
	q.pool_name[MAX_POOL_NAME_LEN] = 0;
	if (q.ddr_id >= MSP_MAX_DDR) {
		ms_err("%s:Check ddrid(%u) fail\n", __func__, q.ddr_id);
		return -EINVAL;
	}
	spin_lock_irqsave(&msp_lock, flags);
	p = msp_pool_by_name(&mgr, q.pool_name, q.ddr_id);
	q.free_size = p ? p->size : 0;
	spin_unlock_irqrestore(&msp_lock, flags);
	if (query_put_free(u, q.free_size, c))
		return -EFAULT;
	return 0;
}

/* ---- /dev/ms ---- */

/*
 * 32-bit callers on the AArch64 kernel: the AArch32 layouts (the vendor's
 * v2.57 numbers), converted at the edge; the handlers below work on the
 * native structures. c: the caller is a compat task.
 */
#if NVT_HAVE_COMPAT
struct ms_buf32 {
	int ddr_id;
	u32 addr_pa, addr_va;
	int size;
	u32 addr_pa2, addr_va2;
	int size2;
	char pool_name[MAX_POOL_NAME_LEN + 1];
	u32 alloc_tag;
};
struct ms_alloc32 {
	struct ms_buf32 info;
	char user_name[32];
};
struct ms_query32 {
	u32 addr_pa, ddr_id;
	char pool_name[MAX_POOL_NAME_LEN + 1];
	u32 free_size;
};
struct ms_layout32 {
	compat_uptr_t layout_attr;
	int layout_attr_nr;
	int user_del_layout;
	char pool_name[MAX_POOL_NAME_LEN + 1];
};
struct ms_list32 {			/* GET_POOL_BUF_INFO and GET_POOL_LAYOUT */
	int nr;
	compat_uptr_t list;
	char pool_name[MAX_POOL_NAME_LEN + 1];
};
struct ms_bufinfo32 {
	u32 phy_addr, buf_size;
};
NVT_COMPAT_SIZE(struct ms_alloc32, 0x60);
NVT_COMPAT_OFFSET(struct ms_alloc32, info.alloc_tag, 0x3c);
NVT_COMPAT_SIZE(struct ms_query32, 0x2c);
NVT_COMPAT_SIZE(struct ms_layout32, 0x2c);
NVT_COMPAT_SIZE(struct ms_list32, 0x28);
NVT_COMPAT_SIZE(struct ms_bufinfo32, 8);
#define USR_MS32_ALLOC_BUFFER		_IOWR(USR_MS_IOC_MAGIC, 1, struct ms_alloc32)
#define USR_MS32_FREE_BUFFER		_IOWR(USR_MS_IOC_MAGIC, 2, struct ms_alloc32)
#define USR_MS32_GET_BUFFER_SZ		_IOWR(USR_MS_IOC_MAGIC, 3, struct ms_query32)
#define USR_MS32_POOL_LAYOUT		_IOWR(USR_MS_IOC_MAGIC, 4, struct ms_layout32)
#define USR_MS32_GET_POOL_BUF_INFO	_IOWR(USR_MS_IOC_MAGIC, 5, struct ms_list32)
#define USR_MS32_GET_POOL_SIZE		_IOWR(USR_MS_IOC_MAGIC, 6, struct ms_query32)
#define USR_MS32_GET_POOL_LAYOUT	_IOWR(USR_MS_IOC_MAGIC, 7, struct ms_list32)
static_assert(USR_MS32_ALLOC_BUFFER == 0xC0604D01 && USR_MS32_GET_BUFFER_SZ == 0xC02C4D03 &&
	      USR_MS32_POOL_LAYOUT == 0xC02C4D04 && USR_MS32_GET_POOL_BUF_INFO == 0xC0284D05 &&
	      USR_MS32_GET_POOL_LAYOUT == 0xC0284D07, "the AArch32 numbers");
#endif

static int alloc_in(ms_usr_alloc_info_t *a, const void __user *u, bool c)
{
#if NVT_HAVE_COMPAT
	if (c) {
		struct ms_alloc32 s;

		if (copy_from_user(&s, u, sizeof(s)))
			return -EFAULT;
		memset(a, 0, sizeof(*a));
		a->info.ddr_id = s.info.ddr_id;
		a->info.addr_pa = s.info.addr_pa;
		a->info.addr_va = s.info.addr_va;
		a->info.size = s.info.size;
		a->info.addr_pa2 = s.info.addr_pa2;
		a->info.addr_va2 = s.info.addr_va2;
		a->info.size2 = s.info.size2;
		memcpy(a->info.pool_name, s.info.pool_name, sizeof(a->info.pool_name));
		a->info.alloc_tag = s.info.alloc_tag;
		memcpy(a->user_name, s.user_name, sizeof(a->user_name));
		return 0;
	}
#endif
	return copy_from_user(a, u, sizeof(*a)) ? -EFAULT : 0;
}

/* only the physical address of an allocation goes back */
static int alloc_put_pa(void __user *u, unsigned int pa, bool c)
{
#if NVT_HAVE_COMPAT
	if (c)
		return put_user(pa, &((struct ms_alloc32 __user *)u)->info.addr_pa);
#endif
	return put_user((unsigned long)pa, &((ms_usr_alloc_info_t __user *)u)->info.addr_pa);
}

static int query_in(ms_usr_query_size_t *q, const void __user *u, bool c)
{
#if NVT_HAVE_COMPAT
	if (c) {
		struct ms_query32 s;

		if (copy_from_user(&s, u, sizeof(s)))
			return -EFAULT;
		q->addr_pa = s.addr_pa;
		q->ddr_id = s.ddr_id;
		memcpy(q->pool_name, s.pool_name, sizeof(q->pool_name));
		q->free_size = s.free_size;
		return 0;
	}
#endif
	return copy_from_user(q, u, sizeof(*q)) ? -EFAULT : 0;
}

static int query_put_free(void __user *u, unsigned int v, bool c)
{
#if NVT_HAVE_COMPAT
	if (c)
		return put_user(v, &((struct ms_query32 __user *)u)->free_size);
#endif
	return put_user(v, &((ms_usr_query_size_t __user *)u)->free_size);
}

/* the count, pointer and name of a GET_POOL_BUF_INFO / GET_POOL_LAYOUT request */
static int list_in(int *nr, void __user **list, char *name, const void __user *u, bool c)
{
#if NVT_HAVE_COMPAT
	if (c) {
		struct ms_list32 s;

		if (copy_from_user(&s, u, sizeof(s)))
			return -EFAULT;
		*nr = s.nr;
		*list = compat_ptr(s.list);
		memcpy(name, s.pool_name, MAX_POOL_NAME_LEN + 1);
		return 0;
	}
#endif
	{
		ms_user_pool_buf_info_t s;	/* the same head as ms_user_get_pool_layout_t */

		BUILD_BUG_ON(offsetof(ms_user_pool_buf_info_t, buf_info) !=
			     offsetof(ms_user_get_pool_layout_t, layout) ||
			     offsetof(ms_user_pool_buf_info_t, pool_name) !=
			     offsetof(ms_user_get_pool_layout_t, pool_name));
		if (copy_from_user(&s, u, sizeof(s)))
			return -EFAULT;
		*nr = s.buf_info_nr;
		*list = (void __user *)s.buf_info;
		memcpy(name, s.pool_name, MAX_POOL_NAME_LEN + 1);
		return 0;
	}
}

static int is_user_tag(unsigned int tag)
{
	return tag == MS_USR || tag == MS_LIB;
}

/*
 * USR_MS_ALLOC_BUFFER on a request in the kernel (the ioctl's copy, or
 * NA51068's converted one): 0 and info.addr_pa the buffer's, or an error
 * (-ENOMEM: none free, info.addr_pa 0). ms_pool_unalloc() gives it back.
 */
long ms_pool_alloc(ms_usr_alloc_info_t *a)
{
	unsigned long flags;
	struct msp_pool *p;
	struct msp_buf *b = NULL;
	long ret = 0;

	a->info.pool_name[MAX_POOL_NAME_LEN] = 0;
	a->user_name[sizeof(a->user_name) - 1] = 0;
	if (a->info.size <= 0 || (unsigned int)a->info.ddr_id >= MSP_MAX_DDR) {
		ms_err("%s:Check alloc param fail,size(%d), ddrid(%d)\n", __func__, a->info.size,
		       a->info.ddr_id);
		return -EINVAL;
	}
	if (!is_user_tag(a->info.alloc_tag)) {
		ms_err("%s:Check alloc tag fail, alloc_tag=%d\n", __func__, a->info.alloc_tag);
		return -EINVAL;
	}
	spin_lock_irqsave(&msp_lock, flags);
	p = msp_pool_by_name(&mgr, a->info.pool_name, a->info.ddr_id);
	if (!p)
		ret = -EINVAL;
	else if (p->type != MS_FIXED_BUF)
		ret = -EACCES;
	else
		b = msp_user_alloc(p, a->info.size, a->info.alloc_tag, a->user_name);
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret == -EINVAL)
		ms_err("pool(%s) not exist\n", a->info.pool_name);
	if (ret)
		return ret;
	if (!b) {
		ms_err("*alloc buf size(%d) from pool(%s) fail\n", a->info.size, a->info.pool_name);
		a->info.addr_pa = 0;
		return -ENOMEM;
	}
	ms_dbg(1, "%s:pool(%s) pa(%#x) sz(%d) caller(%#x)\n", __func__, a->info.pool_name, b->pa,
	       a->info.size, a->info.alloc_tag);
	/* as the vendor: only the address goes back (no mapping for user space) */
	a->info.addr_pa = b->pa;
	return 0;
}

/* the buffer ms_pool_alloc() gave, when the caller could not be told of it (if still there) */
void ms_pool_unalloc(const ms_usr_alloc_info_t *a)
{
	unsigned long flags;
	struct msp_pool *p;
	struct msp_buf *b;
	int freed = 0;

	spin_lock_irqsave(&msp_lock, flags);
	b = msp_buf_by_pa(&mgr, a->info.addr_pa, a->info.ddr_id);
	p = b ? b->pool : NULL;
	if (b && b->user_buf)
		msp_buf_free(&mgr, b, a->info.alloc_tag, &freed);
	if (freed && p)
		after_free(p, a->info.alloc_tag, flags);
	else
		spin_unlock_irqrestore(&msp_lock, flags);
}

static long ioc_alloc(void __user *u, bool c)
{
	ms_usr_alloc_info_t a;
	long ret;

	if (alloc_in(&a, u, c))
		return -EFAULT;
	ret = ms_pool_alloc(&a);
	if (ret && ret != -ENOMEM)
		return ret;
	if (alloc_put_pa(u, a.info.addr_pa, c)) {
		/* the caller never learns the address: the buffer goes back */
		if (!ret)
			ms_pool_unalloc(&a);
		return -EFAULT;
	}
	return ret;
}

/* USR_MS_FREE_BUFFER on a request in the kernel (the ioctl's copy, or NA51068's converted one) */
long ms_pool_free(const ms_usr_alloc_info_t *a)
{
	unsigned long flags;
	struct msp_pool *p = NULL;
	struct msp_buf *b;
	int ret, freed = 0;

	if (!is_user_tag(a->info.alloc_tag))
		return -EINVAL;
	if ((unsigned int)a->info.ddr_id >= MSP_MAX_DDR || a->info.addr_pa > U32_MAX) {
		ms_err("%s:Check alloc size(%d) ddrid(%d) fail\n", __func__, a->info.size,
		       a->info.ddr_id);
		return -EINVAL;
	}
	spin_lock_irqsave(&msp_lock, flags);
	/* also a buffer of a destroyed pool (detached), still held */
	b = msp_buf_by_pa(&mgr, a->info.addr_pa, a->info.ddr_id);
	if (!b && !msp_fixed_pool_by_pa(&mgr, a->info.addr_pa, a->info.ddr_id)) {
		spin_unlock_irqrestore(&msp_lock, flags);
		ms_err("ms_ioctl_free_buf:pa(%#lx) ddrid(%d) fail\n", a->info.addr_pa, a->info.ddr_id);
		return -ENOENT;
	}
	if (!b) {
		spin_unlock_irqrestore(&msp_lock, flags);
		ms_err("%s:Can't find buf(%#lx), ddrid(%d)\n", __func__, a->info.addr_pa,
		       a->info.ddr_id);
		return -ENOMEM;
	}
	p = b->pool;
	ret = msp_buf_free(&mgr, b, a->info.alloc_tag, &freed);
	if (freed && p)
		after_free(p, a->info.alloc_tag, flags);
	else
		spin_unlock_irqrestore(&msp_lock, flags);
	if (ret < 0) {
		ms_err("ms_ioctl_free_buf:pa(%#lx) call(%#x) ret(%d) fail\n", a->info.addr_pa,
		       a->info.alloc_tag, ret);
		return -ENOMEM;
	}
	return 0;
}

static long ioc_free(void __user *u, bool c)
{
	ms_usr_alloc_info_t a;

	if (alloc_in(&a, u, c))
		return -EFAULT;
	return ms_pool_free(&a);
}

static long ioc_query_size(void __user *u, bool c)
{
	ms_usr_query_size_t q;
	unsigned long flags;
	struct msp_buf *b;
	unsigned int left = 0;
	long ret = 0;

	if (query_in(&q, u, c))
		return -EFAULT;
	if (!q.addr_pa || q.addr_pa > U32_MAX || q.ddr_id >= MSP_MAX_DDR)
		return -EINVAL;
	spin_lock_irqsave(&msp_lock, flags);
	if (!msp_fixed_pool_by_pa(&mgr, q.addr_pa, q.ddr_id)) {
		ret = -ENOENT;
	} else {
		b = msp_buf_by_pa(&mgr, q.addr_pa, q.ddr_id);
		if (!b)
			ret = -ENOENT;
		else if (b->end <= q.addr_pa)
			ret = -ENOMEM;
		else
			left = b->end - q.addr_pa + 1;	/* bytes from pa to the buffer's end */
	}
	spin_unlock_irqrestore(&msp_lock, flags);
	if (ret) {
		ms_dbg(1, "query_size pa(%#lx) fail\n", q.addr_pa);
		return ret;
	}
	if (query_put_free(u, left, c))
		return -EFAULT;
	return 0;
}

static long ioc_layout(void __user *uarg, bool c)
{
	ms_user_fixed_pool_layout_t u;
	ms_fixed_buf_des_t *des;
	ms_hybrid_pool_info_t h;
	ms_fixed_pool_layout_t l;
	unsigned long flags;
	struct msp_pool *p = NULL;
	long ret = 0;
	int i, busy = 0, ver = 0;

#if NVT_HAVE_COMPAT
	if (c) {
		struct ms_layout32 s;

		if (copy_from_user(&s, uarg, sizeof(s)))
			return -EFAULT;
		u.layout_attr = (ms_user_layout_attr_t *)compat_ptr(s.layout_attr);
		u.layout_attr_nr = s.layout_attr_nr;
		u.user_del_layout = s.user_del_layout;
		memcpy(u.pool_name, s.pool_name, sizeof(u.pool_name));
	} else
#endif
	if (copy_from_user(&u, uarg, sizeof(u)))
		return -EFAULT;
	u.pool_name[MAX_POOL_NAME_LEN] = 0;
	des = kcalloc(MSP_MAX_USER_LAYOUT + 1, sizeof(*des), GFP_KERNEL);
	if (!des)
		return -EFAULT;
	spin_lock_irqsave(&msp_lock, flags);
	for (i = 0; i < MSP_MAX_DDR && !p; i++)
		p = msp_pool_by_name(&mgr, u.pool_name, i);
	if (p) {
		p->by_user = !u.user_del_layout;
		busy = !msp_list_empty(&p->used);
		ver = p->gs_ver;
	}
	spin_unlock_irqrestore(&msp_lock, flags);
	if (!p) {
		ms_err("pool(%s) not exist\n", u.pool_name);
		ret = -ENOENT;
		goto out;
	}
	ms_dbg(1, "attr_nr=%d,pool(%s),is_layout_by_user(%d)\n", u.layout_attr_nr, u.pool_name,
	       !u.user_del_layout);
	h.layout_pool = (ms_pool_t *)p;
	h.layout_attr = &l;
	l.fbds = des;
	l.user_layout = 1;
	if (!u.user_del_layout) {
		if (u.layout_attr_nr < 0 || u.layout_attr_nr > MSP_MAX_USER_LAYOUT) {
			ms_err("fbds_nr(%d) > MAX_USER_LAYOUT_NU(%d)\n", u.layout_attr_nr,
			       MSP_MAX_USER_LAYOUT);
			ret = -EFAULT;
			goto out;
		}
		if (copy_from_user(des, (void __user *)u.layout_attr,
				   u.layout_attr_nr * sizeof(*des))) {
			ret = -EFAULT;
			goto out;
		}
		for (i = 0; i < u.layout_attr_nr; i++)
			if (des[i].size < des[i].range) {
				ms_err("Chekc range(%u) > size(%u) fail!\n", des[i].range,
				       des[i].size);
				ret = -EFAULT;
				goto out;
			}
		if (busy) {
			ms_err("pool(%s) has buf in-used,need stop module to free all buf\n",
			       u.pool_name);
			ret = -EFAULT;
			goto out;
		}
		ret = fixed_layout_change(&h, 1, ver, false) < 0 ? -EFAULT : 0;
	} else {
		/* back to gs: a token layout, twice, so no user layout is left */
		des[0].size = 0x80;
		des[0].nr = 1;
		if (fixed_layout_change(&h, 1, ver, false) < 0 ||
		    fixed_layout_change(&h, 1, ver, false) < 0) {
			ms_err("ms_fixed_pool_layout_change fail\n");
			ret = -EFAULT;
		}
	}
out:
	kfree(des);
	return ret;
}

#define MSP_MAX_BUF_INFO	0xFFF

static long ioc_buf_info(void __user *uarg, bool c)
{
	ms_user_pool_buf_info_t u;
	ms_user_pool_buf_info_t __user *up = uarg;	/* buf_info_nr at 0 in both widths */
	ms_user_buf_info_t *info = NULL;
	void __user *list;
	unsigned long flags;
	struct msp_pool *p = NULL;
	int i, n;

	if (list_in(&u.buf_info_nr, &list, u.pool_name, uarg, c))
		return -EFAULT;
	u.buf_info = (ms_user_buf_info_t *)list;
	u.pool_name[MAX_POOL_NAME_LEN] = 0;
	if (u.buf_info_nr > MSP_MAX_BUF_INFO) {
		ms_err("buf_info_nr(%d)>=max alloc number(%d) fail\n", u.buf_info_nr,
		       MSP_MAX_BUF_INFO);
		return -EINVAL;
	}
	if (u.buf_info_nr > 0 && u.buf_info) {
		info = kcalloc(u.buf_info_nr, sizeof(*info), GFP_KERNEL);
		if (!info)
			return -ENOMEM;
	}
	spin_lock_irqsave(&msp_lock, flags);
	for (i = 0; i < MSP_MAX_DDR && !p; i++)
		p = msp_pool_by_name(&mgr, u.pool_name, i);
	n = p ? msp_pool_buf_info(p, info, info ? u.buf_info_nr : 0) : 0;
	spin_unlock_irqrestore(&msp_lock, flags);
	if (!p) {
		kfree(info);
		return -ENOENT;
	}
	if (put_user(n, &up->buf_info_nr)) {
		kfree(info);
		return -EFAULT;
	}
#if NVT_HAVE_COMPAT
	if (c && info && n) {
		struct ms_bufinfo32 __user *o = list;

		for (i = 0; i < n; i++)
			if (put_user((u32)info[i].phy_addr, &o[i].phy_addr) ||
			    put_user(info[i].buf_size, &o[i].buf_size)) {
				kfree(info);
				return -EFAULT;
			}
	} else
#endif
	if (info && n && copy_to_user(list, info, n * sizeof(*info))) {
		kfree(info);
		return -EFAULT;
	}
	kfree(info);
	return 0;
}

/* USR_MS_GET_POOL_LAYOUT: the fixed pool's current layout */
static long ioc_get_layout(void __user *uarg, bool c)
{
	ms_user_get_pool_layout_t u;
	ms_user_get_pool_layout_t __user *up = uarg;	/* layout_nr at 0 in both widths */
	ms_user_layout_info_t *info;
	void __user *list;
	unsigned long flags;
	struct msp_pool *p = NULL;
	int i, n = 0;

	/* the entries are 16 bytes in both widths */
	if (list_in(&u.layout_nr, &list, u.pool_name, uarg, c))
		return -EFAULT;
	u.layout = (ms_user_layout_info_t *)list;
	u.pool_name[MAX_POOL_NAME_LEN] = 0;
	if (u.layout_nr <= 0 || u.layout_nr > MSP_MAX_SUBPOOL || !u.layout)
		return -EINVAL;
	info = kcalloc(u.layout_nr, sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	spin_lock_irqsave(&msp_lock, flags);
	for (i = 0; i < MSP_MAX_DDR && !p; i++)
		p = msp_pool_by_name(&mgr, u.pool_name, i);
	if (p && p->type == MS_FIXED_BUF && p->cur)
		for (; n < p->cur->nsub && n < u.layout_nr; n++) {
			info[n].size = p->cur->sub[n].e_size;
			info[n].nr = p->cur->sub[n].nr;
			info[n].range = p->cur->sub[n].range;
		}
	spin_unlock_irqrestore(&msp_lock, flags);
	if (!p) {
		kfree(info);
		return -ENOENT;
	}
	if (put_user(n, &up->layout_nr) ||
	    (n && copy_to_user((void __user *)u.layout, info, n * sizeof(*info)))) {
		kfree(info);
		return -EFAULT;
	}
	kfree(info);
	return 0;
}

static long ioc_ring(void __user *uarg)
{
	ms_usr_ringbuf_state_t r;
	unsigned long flags;
	size_t len;
	int i, ret = 0;

	if (copy_from_user(&r, uarg, sizeof(r)))
		return -EFAULT;
	r.pool_name[MAX_POOL_NAME_LEN] = 0;
	/* the vendor matches the name without its last two characters ("venc_0": "venc") */
	len = strlen(r.pool_name);
	len = len >= 2 ? len - 2 : sizeof(r.pool_name);
	spin_lock_irqsave(&msp_lock, flags);
	for (i = 0; i < MSP_MAX_DDR; i++) {
		struct msp_link *l;

		for (l = mgr.ddr[i].pools.next; l != &mgr.ddr[i].pools; l = l->next) {
			struct msp_pool *p = msp_entry(l, struct msp_pool, node);

			if (p->type == MS_VARLEN_BUF && !strncmp(p->name, r.pool_name, len))
				p->ring_state = r.state == 1;
		}
	}
	spin_unlock_irqrestore(&msp_lock, flags);
	return ret;
}

long ms_pool_ioctl(unsigned int cmd, unsigned long arg)
{
	void __user *u = (void __user *)arg;

	switch (cmd) {
	case USR_MS_ALLOC_BUFFER:
		return ioc_alloc(u, false);
	case USR_MS_FREE_BUFFER:
		return ioc_free(u, false);
	case USR_MS_GET_BUFFER_SZ:
		return ioc_query_size(u, false);
	case USR_MS_POOL_LAYOUT:
		return ioc_layout(u, false);
	case USR_MS_GET_POOL_BUF_INFO:
		return ioc_buf_info(u, false);
	case USR_MS_GET_POOL_SIZE:
		/* the vendor falls through into the ring-buffer case here (a bug) */
		return pool_size_ioctl(u, false);
	case USR_MS_GET_POOL_LAYOUT:
		return ioc_get_layout(u, false);
	case USR_MS_SET_RINGBUF_STATE:
		return ioc_ring(u);
	default:
		ms_err("Unknown ioctl cmd(%#x)\n", cmd);
		return -ENOTTY;
	}
}

#if NVT_HAVE_COMPAT
/* a 32-bit caller: the AArch32 numbers and layouts */
long ms_pool_compat_ioctl(unsigned int cmd, unsigned long arg)
{
	void __user *u = compat_ptr(arg);

	switch (cmd) {
	case USR_MS32_ALLOC_BUFFER:
		return ioc_alloc(u, true);
	case USR_MS32_FREE_BUFFER:
		return ioc_free(u, true);
	case USR_MS32_GET_BUFFER_SZ:
		return ioc_query_size(u, true);
	case USR_MS32_POOL_LAYOUT:
		return ioc_layout(u, true);
	case USR_MS32_GET_POOL_BUF_INFO:
		return ioc_buf_info(u, true);
	case USR_MS32_GET_POOL_SIZE:
		return pool_size_ioctl(u, true);
	case USR_MS32_GET_POOL_LAYOUT:
		return ioc_get_layout(u, true);
	case USR_MS_SET_RINGBUF_STATE:	/* the same layout */
		return ioc_ring(u);
	default:
		ms_err("Unknown 32-bit ioctl cmd(%#x)\n", cmd);
		return -ENOTTY;
	}
}
#endif
