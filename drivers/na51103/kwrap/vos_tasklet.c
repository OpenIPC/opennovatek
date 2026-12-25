// SPDX-License-Identifier: GPL-2.0
/*
 * VOS tasklets: struct vos_tasklet_struct is handed to the kernel's tasklet
 * calls as a struct tasklet_struct (5.10 layout, checked at build time).
 */
#include <linux/kernel.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <kwrap/tasklet.h>
#include "kwrap_internal.h"

static struct tasklet_struct *to_tasklet(struct vos_tasklet_struct *t)
{
	BUILD_BUG_ON(sizeof(struct vos_tasklet_struct) != sizeof(struct tasklet_struct));
	BUILD_BUG_ON(offsetof(struct vos_tasklet_struct, state) != offsetof(struct tasklet_struct, state));
	BUILD_BUG_ON(offsetof(struct vos_tasklet_struct, count) != offsetof(struct tasklet_struct, count));
	BUILD_BUG_ON(offsetof(struct vos_tasklet_struct, usecallback) !=
		     offsetof(struct tasklet_struct, use_callback));
	BUILD_BUG_ON(offsetof(struct vos_tasklet_struct, func) != offsetof(struct tasklet_struct, func));
	BUILD_BUG_ON(offsetof(struct vos_tasklet_struct, data) != offsetof(struct tasklet_struct, data));
	return (struct tasklet_struct *)t;
}

void vos_tasklet_init(struct vos_tasklet_struct *t, void (*func)(unsigned long), unsigned long data)
{
	tasklet_init(to_tasklet(t), func, data);
}
EXPORT_SYMBOL(vos_tasklet_init);

void vos_tasklet_schedule(struct vos_tasklet_struct *t)
{
	tasklet_schedule(to_tasklet(t));
}
EXPORT_SYMBOL(vos_tasklet_schedule);

void vos_tasklet_hi_schedule(struct vos_tasklet_struct *t)
{
	tasklet_hi_schedule(to_tasklet(t));
}
EXPORT_SYMBOL(vos_tasklet_hi_schedule);

void vos_tasklet_kill(struct vos_tasklet_struct *t)
{
	tasklet_kill(to_tasklet(t));
}
EXPORT_SYMBOL(vos_tasklet_kill);
