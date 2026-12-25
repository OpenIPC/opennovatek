/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Host stand-ins for the kernel services open_vpd's data path and
 * NA51068's front use (vpd_uaccess_test, vpd68_uaccess_test): one thread,
 * so locks are counters and waits only move the clock. Memory comes from
 * malloc; user memory is <linux/uaccess.h>'s simulated arena.
 */
#ifndef VPD_HOST_H
#define VPD_HOST_H

#include <linux/kernel.h>
#include <linux/uaccess.h>
#include <sys/types.h>	/* loff_t */

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
typedef unsigned int gfp_t;
typedef unsigned int fmode_t;

#define GFP_KERNEL	0u
#define __GFP_ZERO	1u
#define PAGE_SIZE	4096
#define O_RDONLY	0

/* ---- memory ---- */
static int host_live_allocs;

static inline void *host_alloc(size_t n, int zero)
{
	void *p = zero ? calloc(1, n ? n : 1) : malloc(n ? n : 1);

	if (p)
		host_live_allocs++;
	return p;
}

static inline void host_free(const void *p)
{
	if (p)
		host_live_allocs--;
	free((void *)p);
}

#define kmalloc(n, f)			host_alloc((n), (f) & __GFP_ZERO)
#define kzalloc(n, f)			host_alloc((n), 1)
#define kcalloc(n, s, f)		host_alloc((size_t)(n) * (s), 1)
#define kmalloc_array(n, s, f)		host_alloc((size_t)(n) * (s), 0)
#define kvmalloc(n, f)			host_alloc((n), (f) & __GFP_ZERO)
#define kvzalloc(n, f)			host_alloc((n), 1)
#define kvmalloc_array(n, s, f)		host_alloc((size_t)(n) * (s), 0)
#define kvcalloc(n, s, f)		host_alloc((size_t)(n) * (s), 1)
#define vmalloc(n)			host_alloc((n), 0)
#define vzalloc(n)			host_alloc((n), 1)
#define kfree(p)			host_free(p)
#define kvfree(p)			host_free(p)
#define vfree(p)			host_free(p)

/* ---- locks, atomics, the clock, waits ---- */
struct mutex { int held; };
#define DEFINE_MUTEX(m)			struct mutex m
#define mutex_lock(m)			((m)->held++)
#define mutex_unlock(m)			((m)->held--)

typedef struct { int counter; } atomic_t;
#define atomic_read(a)			((a)->counter)
#define atomic_inc(a)			((a)->counter++)
#define atomic_add(n, a)		((a)->counter += (n))
typedef struct { long long counter; } atomic64_t;
#define atomic64_read(a)		((a)->counter)
#define atomic64_inc(a)			((a)->counter++)
#define atomic64_add(n, a)		((a)->counter += (n))

typedef struct { int dummy; } wait_queue_head_t;

static unsigned long jiffies = 100000;
#define msecs_to_jiffies(ms)		((unsigned long)(ms))
#define time_after(a, b)		((long)((b) - (a)) < 0)
#define jiffies_to_msecs(j)		((unsigned int)(j))
/* nothing arrives while a test waits: the time passes */
#define wait_event_interruptible_timeout(wq, cond, t) ({ jiffies += (t); (cond) ? 1L : 0L; })

/* ---- bits, files ---- */
static inline int test_and_set_bit(unsigned int nr, unsigned long *a)
{
	unsigned long m = 1ul << (nr % (8 * sizeof(long)));
	int old = !!(a[nr / (8 * sizeof(long))] & m);

	a[nr / (8 * sizeof(long))] |= m;
	return old;
}

struct file { int dummy; };
struct seq_file;
#define seq_printf(m, ...)		((void)(m))
#define IS_ERR(p)			((unsigned long)(p) >= (unsigned long)-4095)
#define ERR_PTR(e)			((void *)(long)(e))
static inline struct file *filp_open(const char *n, int f, int m)
{
	(void)n; (void)f; (void)m;
	return ERR_PTR(-ENOENT);
}
#define filp_close(f, o)		((void)0)
static inline long kernel_read(struct file *f, void *b, size_t n, loff_t *pos)
{
	(void)f; (void)b; (void)n; (void)pos;
	return -ENOENT;
}

#define EXPORT_SYMBOL(s)
#define static_assert(c, m)		_Static_assert(c, m)
#define div_u64(a, b)			((a) / (b))

#endif
