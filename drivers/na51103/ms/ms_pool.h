/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_ms buffer pools, the part without kernel services (msp_*): pools,
 * fixed layouts (sub-pools of equal buffers), variable-length layouts
 * (slots used as ring buffers), buffers with owner tags and counts, the
 * user buffers of /dev/ms, and the waiters for a free fixed buffer.
 *
 * No locking here: ms_pool.c holds one spinlock around every call, maps
 * the physical ranges and runs the waiters' callbacks once it has dropped
 * the lock. tests/ms_pool_test.c builds this file on the host.
 *
 * Addresses are 32-bit physical addresses (the SoC's); "end" values are
 * inclusive, as in the vendor module.
 */
#ifndef MS_POOL_H
#define MS_POOL_H

#ifndef HOST_TEST
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/kernel.h>
#include <linux/jiffies.h>
#define MSP_ZALLOC(sz)		kzalloc(sz, GFP_ATOMIC)
#define MSP_FREE(p)		kfree(p)
#define MSP_NOW()		jiffies_to_msecs(jiffies)
#include <linux/math64.h>
#define MSP_DIV64(a, b)		div64_u64(a, b)
#else
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#define MSP_ZALLOC(sz)		msp_host_zalloc(sz)
#define MSP_FREE(p)		free(p)
#define MSP_NOW()		msp_host_now()
#define MSP_DIV64(a, b)		((unsigned long long)(a) / (unsigned long long)(b))
void *msp_host_zalloc(size_t sz);
unsigned int msp_host_now(void);
#endif

#include <kflow_common/ms.h>

#define MSP_MAX_DDR		8	/* ms_mgr: eight DDR managers */
#define MSP_MAX_SUBPOOL		64	/* MAX_NR_FIXED_SUBPOOL */
#define MSP_MAX_USER_LAYOUT	64	/* MAX_USER_LAYOUT_NU */
#define MSP_MAX_SLOT		159	/* slots of one variable layout (vendor: < 160) */
#define MSP_NAMES		4	/* names of one hybrid pool */
#define MSP_NAME_LEN		32
#define MSP_ALIGN		MS_BUF_ALIGNMENT	/* 256 */
#define MSP_VAR_ALIGN		64	/* variable buffers inside a slot */
#define MSP_PAGE		4096	/* ring mode and completion granularity */

#define MSP_FIXED_MAGIC		0x5A5A7878	/* FIXED_REAL_BUF_MAGIC_HEAD */
#define MSP_VARLEN_MAGIC	0x23017A88	/* VARLEN_REAL_BUF_MAGIC_HEAD */
#define MSP_FREED_MAGIC		0xDEDEDEDE	/* HEADER_MAGIC: a freed layout buffer */

/* flag_array[] of ms_pool_create() (ms_core.h FLAG_*) */
#define MSP_FLAG_FORBID_FREE_POOL	(1 << 2)
#define MSP_FLAG_CANFROM_FREE_POOL	(1 << 3)

static inline unsigned int msp_align(unsigned int v, unsigned int a)
{
	return (v + a - 1) & ~(a - 1);
}

struct msp_link {
	struct msp_link *next, *prev;
};

struct msp_pool;
struct msp_mgr;
struct msp_flayout;
struct msp_vlayout;
struct msp_slot;

/*
 * A buffer: the handle ("header") gs and the user ioctls get back. Fixed
 * buffers of a layout live in their sub-pool's array for as long as the
 * layout does; out-of-layout and variable buffers are allocated one by one.
 */
struct msp_buf {
	unsigned int magic;
	struct msp_pool *pool;		/* the pool it came from (may be the spare pool) */
	unsigned int pa, size;		/* user address and size */
	unsigned int pa2, size2;	/* variable: second fragment (ring wrap), else 0 */
	unsigned long va, va2;
	int ddr;
	unsigned int begin, end;	/* occupied range, alignment included */
	unsigned int begin2, end2;	/* second fragment's range (end2 0: none) */
	unsigned int owner_tag;		/* MS_TAG bits holding it */
	unsigned int free_tag;		/* MS_TAG bits that released it */
	unsigned int alloc_tag;
	int alloc_counter;		/* references */
	unsigned int alloc_fd;
	unsigned int reserve_fd;	/* fd of the last ms_reserve_buffer() */
	user_token_t user;
	char name[MSP_NAME_LEN];
	unsigned int alloc_time;
	unsigned int layout_ver;
	int out_layout;			/* not part of a layout */
	int user_buf;			/* allocated through /dev/ms */
	int in_use;
	int need_complete;		/* variable: not completed yet */
	/* fixed, in a layout */
	struct msp_flayout *flayout;
	int sub;			/* index of the sub-pool */
	/* variable */
	struct msp_vlayout *vlayout;
	int slot;			/* index of the slot, -1 out of layout */
	unsigned int slot_id;
	unsigned int path;		/* path tag of the last ms_reserve_buffer() (bits 24..31) */
	struct msp_link used;		/* pool->used, sorted by begin */
	struct msp_link ulink;		/* ddr user buffers */
	void *map;			/* detached: its pool's mapping, held (map_get) */
};

struct msp_subpool {
	unsigned int e_size;		/* buffer size (the key) */
	unsigned int nr, range;
	unsigned int nr_used;
	unsigned int base, end;		/* its part of the pool */
	unsigned int free_count[4];	/* allocations seen with 0,1,2,>2 left */
	struct msp_buf *bufs;
};

struct msp_flayout {
	unsigned int ver;		/* pool change_ver when built */
	int nsub;
	unsigned int size;		/* bytes */
	int busy;			/* buffers in use */
	struct msp_link link;		/* pool->retired when replaced */
	struct msp_subpool sub[MSP_MAX_SUBPOOL];
};

struct msp_slot {
	unsigned int id, size, window;
	unsigned int begin, end;	/* slot range */
	unsigned int ubegin, uend, usize;	/* used area: the last fragment handed out */
	unsigned int bytes;		/* bytes in use (zeroed when the slot empties) */
	int used_counter;		/* buffers of the slot in use */
	int need_complete;		/* last buffer not completed yet */
	unsigned long va;
};

struct msp_vlayout {
	unsigned int ver;
	int nslot;
	unsigned int size;
	int busy;
	struct msp_link link;
	struct msp_slot slot[MSP_MAX_SLOT];
};

/* a gs job waiting for a fixed buffer (waiting_fixed_buf_t) */
struct msp_waiter {
	struct msp_link link;		/* pool->waiters */
	int (*cb)(void *priv, int size);
	void *priv;
	user_token_t user;
	unsigned int layout_ver;
	unsigned int size;
	struct msp_pool *pool;
	struct msp_pool *ratio_pool;
	unsigned int ratio_size;
	struct msp_waiter *twin;	/* the entry in the ratio pool's list */
	int woken;
};

/* a callback to run after the lock is dropped */
struct msp_wake {
	int (*cb)(void *priv, int size);
	void *priv;
	int size;
};

struct msp_pool {
	struct msp_link node;		/* ddr->pools */
	struct msp_mgr *mgr;
	char name[MSP_NAME_LEN];
	char names[MSP_NAMES][MSP_NAME_LEN];	/* all names of a hybrid pool */
	int nnames;
	int type;			/* MS_FIXED_BUF / MS_VARLEN_BUF */
	int ddr;
	unsigned int pa, size;
	unsigned long va;
	unsigned int flags;		/* flag_array[] entry (vpd_cfg_flag) */
	int gs_ver;			/* version of the last layout from gs */
	unsigned int change_ver;	/* layouts built */
	int can_from_spare;		/* may take buffers from the spare pool */
	int can_from_old;
	int by_user;			/* layout set through /dev/ms: gs layouts ignored */
	int ring_state;			/* variable: 2-fragment buffers allowed */
	int enc_out;			/* named "enc_out_ddr*": halve a failed allocation once */
	int count_sampled;		/* fixed_pool_count: allocations seen since the reset */
	unsigned int layout_start;
	unsigned int layout_end;	/* highest end of the layouts in place */
	unsigned int last_layout_end;
	unsigned int max_buf_end;
	unsigned int used_bytes, max_used_bytes;
	unsigned int alloc_fail;
	struct msp_link used;		/* buffers in use, sorted by begin */
	struct msp_link retired;	/* replaced layouts with buffers in use */
	struct msp_flayout *cur, *old;
	struct msp_vlayout *vcur, *vold;
	struct msp_link waiters;
	void *priv;			/* ms_pool.c: mapping */
};

struct msp_ddr {
	struct msp_link pools;
	struct msp_pool *spare;		/* the "common" pool */
	unsigned int used_bytes;
	int user_cnt;
	struct msp_link user_bufs;
};

struct msp_mgr {
	struct msp_ddr ddr[MSP_MAX_DDR];
	/* va of a pa in a pool being created: set by ms_pool.c */
	struct msp_link orphans;	/* fixed layouts of destroyed pools, buffers still held */
	struct msp_link vorphans;	/* variable ones */
	struct msp_link detached;	/* those buffers */
	unsigned long (*map)(struct msp_pool *p);
	void (*unmap)(struct msp_pool *p);
	/* a detached buffer keeps its destroyed pool's mapping until it is freed */
	void *(*map_get)(struct msp_pool *p);
	void (*map_put)(void *map);
};

/* list helpers */
static inline void msp_list_init(struct msp_link *h)
{
	h->next = h->prev = h;
}

static inline int msp_list_empty(const struct msp_link *h)
{
	return h->next == h;
}

static inline void msp_list_add_before(struct msp_link *n, struct msp_link *pos)
{
	n->prev = pos->prev;
	n->next = pos;
	pos->prev->next = n;
	pos->prev = n;
}

static inline void msp_list_del(struct msp_link *n)
{
	n->prev->next = n->next;
	n->next->prev = n->prev;
	n->next = n->prev = n;
}

#define msp_entry(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))

void msp_mgr_init(struct msp_mgr *m);
/* frees every pool, layout and buffer */
void msp_mgr_release(struct msp_mgr *m);

/* ---- pools ---- */

/*
 * ms_pool_create(): the fixed attributes of one call make one pool, the
 * variable ones another, each covering [start_pa, start_pa + sum of the
 * sizes); out[i] is the pool of attr[i]. 0, or -1 (attributes of
 * different DDRs, bad DDR or type, range overlapping a pool, no memory).
 */
int msp_pool_create(struct msp_mgr *m, struct msp_pool **out, int n,
		    const ms_pool_attribute_t *attr, const int *flags, unsigned int start_pa);
/* 0, or -1 (buffers still in use: the pool stays) */
int msp_pool_destroy(struct msp_mgr *m, struct msp_pool *p);
struct msp_pool *msp_pool_by_name(struct msp_mgr *m, const char *name, int ddr);
struct msp_pool *msp_pool_by_pa(struct msp_mgr *m, unsigned int pa, int ddr);
int msp_pool_valid(struct msp_mgr *m, struct msp_pool *p);
void msp_notify_from_gs(struct msp_pool *p, int ver);

/* ---- fixed layouts ---- */

/*
 * des: {size, nr, range} entries, ended by a zero size or nr. Merged by
 * size, sorted ascending; if they do not fit, the counts are scaled
 * down. 0 (as given), 1 (scaled down) or -1. user: from /dev/ms.
 */
int msp_fixed_layout(struct msp_pool *p, const ms_fixed_buf_des_t *des, int ver, int user);
/*
 * gs's clear: des (sizes only; NULL or empty: none) becomes both the old
 * and the current layout, the whole pool serves out-of-layout buffers.
 * 0, or -1 (by-user pool and des not from the user, or layout failure).
 */
int msp_fixed_layout_clear(struct msp_pool *p, const ms_fixed_buf_des_t *des, int ver, int user);

/* ---- fixed buffers ---- */

struct msp_buf *msp_fixed_alloc(struct msp_pool *p, unsigned int size, user_token_t user,
				const char *name, unsigned int tag, unsigned int fd, int ver,
				int check_ver);
/*
 * Drop one reference of tag. 0 (released or freed), -1 (bad buffer, tag
 * does not hold it), -2 (already free). *freed set when the buffer went
 * back to its pool; *wake_pool is the pool whose waiters to try then.
 */
int msp_buf_free(struct msp_mgr *m, struct msp_buf *b, unsigned int tag, int *freed);
/* the fixed pool of the DDR whose range holds pa */
struct msp_pool *msp_fixed_pool_by_pa(struct msp_mgr *m, unsigned int pa, int ddr);
/* the fixed buffer in use (of a fixed pool) holding pa */
struct msp_buf *msp_buf_by_pa(struct msp_mgr *m, unsigned int pa, int ddr);
struct msp_buf *msp_detached_by_pa(struct msp_mgr *m, unsigned int pa, int ddr,
				   unsigned int magic);
/*
 * ms_reserve_buffer(): the new reference count, -1 (no pool, bad
 * arguments, double reserve, conflicting path), -2 (not a fixed
 * buffer), -5 (no buffer at pa).
 */
int msp_reserve(struct msp_mgr *m, unsigned int pa, unsigned int tag, int ddr, unsigned int fd);
int msp_release(struct msp_mgr *m, unsigned int pa, unsigned int tag, int ddr, int *freed,
		struct msp_pool **pool);
int msp_buf_valid(struct msp_mgr *m, const struct msp_buf *b);

/* ---- queries ---- */

/*
 * ms_get_fixed_buf_nr(): free buffers of size[i] in pools[i] (two pools at
 * most), written to *nr[i]. 1, -1 (none in the first pool), -2 (none in
 * one of them); the spare pool counts as one buffer when it can serve.
 */
int msp_fixed_nr(struct msp_pool **pools, unsigned int *size, unsigned int **nr);
unsigned int msp_alloc_cnt_by_fd(struct msp_pool *p, unsigned int size, unsigned int fd);
int msp_usage_in_order(struct msp_pool *p, int *count, fragment_t *frag);
int msp_check_job_buf_id(struct msp_pool *p, unsigned int max_bid, unsigned int min_bid);

/* ---- waiters ---- */

/* 0, -1 (no such buffer size in the layout), -2 (no memory) */
int msp_wait(struct msp_pool **pools, unsigned int *size, void *priv, user_token_t user,
	     int (*cb)(void *, int));
/* 1 (cancelled), -1 (no such waiter) */
int msp_cancel_wait(struct msp_pool *p, struct msp_pool *sub, user_token_t user);
unsigned int msp_query_wait(struct msp_pool *p);
/*
 * After a free in p: the first waiter (of p, or of any pool of the DDR
 * when p is the spare pool) whose buffer can now be had is marked woken
 * and returned in *w. 1 if one was found.
 */
int msp_wake_scan(struct msp_mgr *m, struct msp_pool *p, struct msp_wake *w);

/* ---- variable layouts and buffers ---- */

int msp_varlen_layout(struct msp_pool *p, const ms_varlen_buf_des_t *des, int ver);
int msp_varlen_layout_clear(struct msp_pool *p, const ms_varlen_buf_des_t *des, int ver);
struct msp_buf *msp_varlen_alloc(struct msp_pool *p, unsigned int slot_id, unsigned int size,
				 unsigned char *need_realloc, user_token_t user,
				 int can_from_free, unsigned int tag);
int msp_varlen_complete(struct msp_pool *p, unsigned int slot_id, struct msp_buf *b,
			const unsigned int *sz);
int msp_varlen_used_counter(struct msp_pool *p, unsigned int slot_id);
int msp_reserve_varlen(struct msp_buf *b, unsigned int tag);
struct msp_buf *msp_varlen_by_pa(struct msp_mgr *m, unsigned int pa);
int msp_release_varlen(struct msp_mgr *m, unsigned int pa, unsigned int tag, int *freed,
		       struct msp_pool **pool);

/* ---- user buffers, clean-up ---- */

/* /dev/ms alloc: a fixed buffer for tag (MS_USR or MS_LIB), on its DDR's user list */
struct msp_buf *msp_user_alloc(struct msp_pool *p, unsigned int size, unsigned int tag,
			       const char *name);
/*
 * Free the user buffers held by MS_LIB (of pool p, or of every pool when
 * p is NULL). The last ms_buf_free() result (0 if none), -1 at the first
 * failure. *wake gets a pool to wake waiters of (NULL: none).
 */
int msp_clear_lib_blk(struct msp_mgr *m, struct msp_pool *p, struct msp_pool **wake);
/*
 * fds of the user buffers pushed (owner MS_JPG/push_in or MS_PUSH/push_out):
 * fds NULL counts them all; else up to n fds (not 0, not MS_USR_FD).
 */
int msp_query_reserve_fd(struct msp_mgr *m, struct msp_pool *p, int n, unsigned int *fds);
/* {pa, size} of each buffer in use, address order; the count (up to n written) */
int msp_pool_buf_info(struct msp_pool *p, ms_user_buf_info_t *info, int n);
unsigned long msp_pa_to_va(struct msp_mgr *m, unsigned int pa, int ddr);
/* largest free space above the layouts */
unsigned int msp_unused_size(struct msp_pool *p);

/* ---- printing (/proc) ---- */

struct msp_out {
	void (*printf)(void *ctx, const char *fmt, ...);
	void *ctx;
};

void msp_show_fixed(struct msp_pool *p, struct msp_out *o);
void msp_show_varlen(struct msp_pool *p, struct msp_out *o);
void msp_show_max_used(struct msp_mgr *m, struct msp_out *o);
void msp_show_user_bufs(struct msp_mgr *m, struct msp_out *o);
void msp_show_fixed_count(struct msp_mgr *m, struct msp_out *o);
/* fixed_pool_count: start a new sampling window */
void msp_count_reset(struct msp_mgr *m);

#endif
