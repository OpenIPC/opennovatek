/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kdrv_ai's in-kernel interface: the NA51103 AI engines (CNN, NUE,
 * NUE2) running link lists, for open_kflow_ai.
 *
 * A job is one link list (the vendor's KDRV_AI_LL_HEAD program: 64-bit
 * register updates, possibly several engine jobs joined by "next ll"
 * commands, ending in a null command). kdrv_ai_submit() queues it on its
 * engine; the engine runs one list at a time, in submission order, and
 * the job's done() is called once the list has ended (status 0), the
 * engine reported a broken list (-EIO) or the job ran past its timeout
 * (-ETIMEDOUT; the engine is reset before the next job starts). done()
 * runs in the interrupt thread or a workqueue: it may submit, not sleep
 * long. kdrv_ai_cancel() ends a submitter's jobs: the running one is
 * stopped (the engine reset), the queued ones taken back, each one's
 * done() called with -ECANCELED before it returns (process context).
 *
 * The vendor's kdrv_ai exports kdrv_ai_open/set/trigger/waitdone with its
 * own parameter structures; the open modules use this interface instead,
 * so the vendor's kflow_ai.ko does not run on open_kdrv_ai.
 */
#ifndef _KDRV_AI_KDRV_AI_H_
#define _KDRV_AI_KDRV_AI_H_

#include <linux/list.h>
#include <linux/types.h>
#include <kdrv_ai/kdrv_ai_ll.h>	/* enum kdrv_ai_eng, the list format */

struct kdrv_ai_job;
typedef void (*kdrv_ai_done_fn)(struct kdrv_ai_job *job, int status);

struct kdrv_ai_job {
	struct list_head node;		/* kdrv_ai's, while queued */
	u64 ll_pa;			/* the list, 4-byte aligned (the models' are) */
	u64 ll_base;			/* added to "offset" updates (bit 59) */
	unsigned int timeout_ms;	/* 0: the module's default */
	kdrv_ai_done_fn done;
	void *ctx;			/* the submitter's */
	/* filled in by kdrv_ai */
	enum kdrv_ai_eng eng;
	int status;
	u64 run_ns;			/* engine time of the list */
};

/* whether an engine was found in the device tree and set up */
bool kdrv_ai_eng_present(enum kdrv_ai_eng eng);
int kdrv_ai_submit(enum kdrv_ai_eng eng, struct kdrv_ai_job *job);
/* run one list and wait for it; returns its status */
int kdrv_ai_run(enum kdrv_ai_eng eng, u64 ll_pa, unsigned int timeout_ms);
/*
 * end the jobs whose ctx is ctx (NULL: all), queued and running, each
 * with done(job, -ECANCELED) before returning; their count
 */
unsigned int kdrv_ai_cancel(void *ctx);
/* reset an engine (idle it, software reset): kflow's recovery path */
void kdrv_ai_engine_reset(enum kdrv_ai_eng eng);
/* kdrv_ai's ai_net_supported_num: the networks kflow serves */
int kdrv_ai_drv_get_net_supported_num(void);

#endif
