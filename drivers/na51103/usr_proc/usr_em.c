// SPDX-License-Identifier: GPL-2.0
/*
 * open_usr_proc: em.ko and ms.ko at run time.
 *
 * em and ms are open_em.ko and open_ms.ko now, but this module still does
 * not link against them, so that it loads without them: the em_*
 * entry points are taken with symbol_get() the first time a job or fd
 * needs them (and again on every later call until they are all there),
 * so em loaded after usr_proc is picked up. The references are dropped at
 * module exit; while held, em cannot be unloaded, as with the vendor
 * module dependency.
 *
 * Job objects come from ms object caches ("USR_user_work",
 * "USR_h26x_param", as the vendor names them) when ms.ko is present at
 * load time, otherwise from slab caches of the same sizes.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <kflow_common/em.h>
#include <kflow_common/ms.h>
#include "usr_int.h"

/* ---- em ---- */

static DEFINE_SPINLOCK(em_lock);
static struct {
	typeof(&em_alloc_fd) alloc_fd;
	typeof(&em_free_fd) free_fd;
	typeof(&em_signal) signal;
	typeof(&em_stopjob) stopjob;
	typeof(&em_user_putjob) putjob;
} em;
static bool em_ok;
static bool em_warned;

static void em_put_all(void)
{
	if (em.alloc_fd)
		symbol_put(em_alloc_fd);
	if (em.free_fd)
		symbol_put(em_free_fd);
	if (em.signal)
		symbol_put(em_signal);
	if (em.stopjob)
		symbol_put(em_stopjob);
	if (em.putjob)
		symbol_put(em_user_putjob);
	memset(&em, 0, sizeof(em));
}

bool usr_em_ready(void)
{
	unsigned long flags;
	bool ok;

	if (smp_load_acquire(&em_ok))
		return true;

	spin_lock_irqsave(&em_lock, flags);
	if (!em_ok) {
		em.alloc_fd = symbol_get(em_alloc_fd);
		em.free_fd = symbol_get(em_free_fd);
		em.signal = symbol_get(em_signal);
		em.stopjob = symbol_get(em_stopjob);
		em.putjob = symbol_get(em_user_putjob);
		if (em.alloc_fd && em.free_fd && em.signal && em.stopjob && em.putjob)
			smp_store_release(&em_ok, true);
		else
			em_put_all();
	}
	ok = em_ok;
	if (!ok && !em_warned) {
		em_warned = true;
		spin_unlock_irqrestore(&em_lock, flags);
		usr_err("em.ko is not loaded: user trigger jobs fail\n");
		return false;
	}
	spin_unlock_irqrestore(&em_lock, flags);
	return ok;
}

unsigned int usr_em_alloc_fd(int type, int chip, int engine, int minor)
{
	return usr_em_ready() ? em.alloc_fd(type, chip, engine, minor) : 0;
}

int usr_em_free_fd(unsigned int fd)
{
	return usr_em_ready() ? em.free_fd(fd) : -ENODEV;
}

int usr_em_signal(int fd, int sig, void *param)
{
	return usr_em_ready() ? em.signal(fd, sig, param) : -ENODEV;
}

int usr_em_stopjob(int fd)
{
	return usr_em_ready() ? em.stopjob(fd) : -ENODEV;
}

int usr_em_putjob(struct video_user_work_t *w)
{
	return usr_em_ready() ? em.putjob(w) : -ENODEV;
}

/* ---- job memory ---- */

struct usr_cache {
	const char *name;
	int size;
	int reserve;
	void *ms;			/* ms cache, or NULL */
	struct kmem_cache *slab;	/* otherwise */
};

static struct usr_cache work_cache = { "USR_user_work", USR_WORK_SIZE, 32 };
static struct usr_cache h26x_cache = { "USR_h26x_param", USR_H26X_PARAM_SIZE, 16 };

static struct {
	typeof(&ms_cache_create) create;
	typeof(&ms_cache_destroy) destroy;
	typeof(&ms_cache_alloc) alloc;
	typeof(&ms_cache_free) free;
} ms;

static void ms_put_all(void)
{
	if (ms.create)
		symbol_put(ms_cache_create);
	if (ms.destroy)
		symbol_put(ms_cache_destroy);
	if (ms.alloc)
		symbol_put(ms_cache_alloc);
	if (ms.free)
		symbol_put(ms_cache_free);
	memset(&ms, 0, sizeof(ms));
}

static int cache_create(struct usr_cache *c)
{
	if (ms.create) {
		c->ms = ms.create(c->size, c->reserve, 1, (char *)c->name);
		if (c->ms)
			return 0;
		pr_warn("usr_proc: ms_cache_create(%s) failed, using slab\n", c->name);
	}
	c->slab = kmem_cache_create(c->name, c->size, 0, 0, NULL);
	return c->slab ? 0 : -ENOMEM;
}

static void cache_destroy(struct usr_cache *c)
{
	if (c->ms)
		ms.destroy(c->ms);
	kmem_cache_destroy(c->slab);
	c->ms = NULL;
	c->slab = NULL;
}

static void *cache_alloc(struct usr_cache *c)
{
	void *p = c->ms ? ms.alloc(c->ms, c->size) : kmem_cache_alloc(c->slab, GFP_ATOMIC);

	if (p)
		memset(p, 0, c->size);
	return p;
}

static void cache_free(struct usr_cache *c, void *p)
{
	if (!p)
		return;
	if (c->ms)
		ms.free(c->ms, p);
	else
		kmem_cache_free(c->slab, p);
}

int usr_mem_init(void)
{
	int ret;

	ms.create = symbol_get(ms_cache_create);
	ms.destroy = symbol_get(ms_cache_destroy);
	ms.alloc = symbol_get(ms_cache_alloc);
	ms.free = symbol_get(ms_cache_free);
	if (!ms.create || !ms.destroy || !ms.alloc || !ms.free)
		ms_put_all();

	ret = cache_create(&work_cache);
	if (ret)
		goto err;
	ret = cache_create(&h26x_cache);
	if (ret) {
		cache_destroy(&work_cache);
		goto err;
	}
	return 0;
err:
	ms_put_all();
	return ret;
}

void usr_mem_exit(void)
{
	cache_destroy(&h26x_cache);
	cache_destroy(&work_cache);
	ms_put_all();
	em_put_all();
	em_ok = false;
}

struct video_user_work_t *usr_work_alloc(void)
{
	return cache_alloc(&work_cache);
}

void usr_work_free(struct video_user_work_t *w)
{
	cache_free(&work_cache, w);
}

h26x_param_set *usr_h26x_alloc(void)
{
	return cache_alloc(&h26x_cache);
}

void usr_h26x_free(h26x_param_set *set)
{
	cache_free(&h26x_cache, set);
}
