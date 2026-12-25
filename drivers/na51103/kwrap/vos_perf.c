// SPDX-License-Identifier: GPL-2.0
/*
 * VOS performance marks on the SoC system timer (timer 0, 1 MHz), read
 * through the kernel's nvt_get_time().
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/soc/nvt/nvt-info.h>
#include <kwrap/perf.h>
#include "kwrap_internal.h"
#include "perf_list.h"

static struct perf_list perf_marks;
static DEFINE_SPINLOCK(perf_lock);

void vos_perf_mark(VOS_TICK *p_tick)
{
	if (!p_tick) {
		vos_err(rtos_perf_debug_level, "p_tick is NULL\n");
		return;
	}
	*p_tick = nvt_get_time();
}
EXPORT_SYMBOL(vos_perf_mark);

VOS_TICK vos_perf_duration(VOS_TICK t_begin, VOS_TICK t_end)
{
	return t_end - t_begin;
}
EXPORT_SYMBOL(vos_perf_duration);

void vos_perf_list_mark(const CHAR *p_name, UINT32 line_no, UINT32 cus_val)
{
	unsigned long fl;

	spin_lock_irqsave(&perf_lock, fl);
	perf_list_add(&perf_marks, p_name, line_no, cus_val, nvt_get_time());
	spin_unlock_irqrestore(&perf_lock, fl);
}
EXPORT_SYMBOL(vos_perf_list_mark);

void vos_perf_list_reset(void)
{
	unsigned long fl;

	spin_lock_irqsave(&perf_lock, fl);
	perf_list_clear(&perf_marks);
	spin_unlock_irqrestore(&perf_lock, fl);
}
EXPORT_SYMBOL(vos_perf_list_reset);

static __printf(2, 3) void perf_out(void *ctx, const char *fmt, ...)
{
	struct va_format vaf;
	va_list ap;

	va_start(ap, fmt);
	vaf.fmt = fmt;
	vaf.va = &ap;
	pr_info("%pV", &vaf);
	va_end(ap);
}

void vos_perf_list_dump(void)
{
	struct perf_list *snap = kmalloc(sizeof(*snap), GFP_KERNEL);
	unsigned long fl;

	if (!snap)
		return;
	spin_lock_irqsave(&perf_lock, fl);
	*snap = perf_marks;
	spin_unlock_irqrestore(&perf_lock, fl);
	perf_list_print(snap, perf_out, NULL);
	kfree(snap);
}
EXPORT_SYMBOL(vos_perf_list_dump);

void vos_perf_init(void)
{
	/* nvt_get_time() maps the timer on its first call: not in atomic context */
	nvt_get_time();
	perf_list_clear(&perf_marks);
}

void vos_perf_exit(void)
{
}
