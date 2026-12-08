/* SPDX-License-Identifier: GPL-2.0 */
/* open_kdrv_ai's engines, shared by kdrv_ai_main.c and kdrv_ai_eng.c */
#ifndef _KDRV_AI_INT_H_
#define _KDRV_AI_INT_H_

#include <linux/clk.h>
#include <linux/ktime.h>
#include <linux/list.h>
#include <linux/platform_device.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <kdrv_ai/kdrv_ai.h>
#include "kdrv_ai_regs.h"

struct kai_eng {
	const struct kai_eng_desc *d;
	void __iomem *base;		/* NULL: not set up */
	bool ready;			/* set up, interrupt too: jobs may come (under lock) */
	bool resetting;			/* being reset with the lock dropped: nothing starts */
	phys_addr_t phys;
	resource_size_t size;
	int irq;
	struct clk *clk;
	char clk_name[24];		/* the board tree's: "<window>.ai" */
	spinlock_t lock;
	struct list_head queue;		/* jobs waiting */
	struct kdrv_ai_job *cur;	/* the list running */
	u32 seq, irq_seq;		/* the running list's start number */
	u32 pending_st, last_ints;
	ktime_t t_start;
	struct delayed_work timeout;
	/* statistics (/proc/kdrv_ai/info) */
	u32 queued;
	u64 jobs, errors, timeouts, resets, busy_ns;
};

extern struct kai_eng kai_engs[3];

int kai_eng_init(struct platform_device *pdev, enum kdrv_ai_eng eng);
void kai_eng_exit(enum kdrv_ai_eng eng);

#endif
