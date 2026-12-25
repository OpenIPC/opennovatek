/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_log: vg_spinlock_t, a vk_spinlock_t that the owning task may take
 * again (recursive). Layout and names of the HDAL SDK's vg_lock.h.
 * Taking an uninitialised lock (bad magic) or releasing one the caller
 * does not own panics, as in the vendor module.
 */
#ifndef _COMM_UTIL_VG_LOCK_H_
#define _COMM_UTIL_VG_LOCK_H_

#include <kwrap/spinlock.h>

#define USE_VG_LOCK		1
#define VG_LOCK_ST_MAGIC	0x6894744F
#define VG_LOCK_FNC_NAME_LEN	32

typedef struct {
	vk_spinlock_t lock;
	struct task_struct *task;	/* owner */
	unsigned int lock_cnt;		/* recursion depth */
	unsigned int magic;
	unsigned long flags;		/* open_log: how the outermost lock was taken */
} vg_spinlock_t;

#define __TYPE_SPINLOCK			0
#define __TYPE_SPINLOCK_IRQ		1
#define __TYPE_SPINLOCK_IRQSAVE		2
#define __TYPE_SEMAPHORE		3

void __vg_raw_lock_init(vg_spinlock_t *vg_spin_lock, int type, const char *func);
void __vg_raw_lock(vg_spinlock_t *vg_spin_lock, unsigned long *flags, int type, const char *func);
void __vg_raw_unlock(vg_spinlock_t *vg_spin_lock, unsigned long *flags, int type, const char *func);

#define VG_DEFINE_SPINLOCK(lockname) \
	vg_spinlock_t lockname = { \
		.lock = __VK_SPIN_LOCK_UNLOCKED(lockname.lock), \
		.task = NULL, \
		.lock_cnt = 0, \
		.magic = VG_LOCK_ST_MAGIC \
	}

#define vg_spin_lock_init(p)			__vg_raw_lock_init(p, __TYPE_SPINLOCK, __func__)
#define vg_spin_lock(p)				__vg_raw_lock(p, NULL, __TYPE_SPINLOCK, __func__)
#define vg_spin_lock_irq(p)			__vg_raw_lock(p, NULL, __TYPE_SPINLOCK_IRQ, __func__)
#define vg_spin_lock_irqsave(p, flags)		__vg_raw_lock(p, &(flags), __TYPE_SPINLOCK_IRQSAVE, __func__)
#define vg_spin_unlock(p)			__vg_raw_unlock(p, NULL, __TYPE_SPINLOCK, __func__)
#define vg_spin_unlock_irqrestore(p, flags)	__vg_raw_unlock(p, &(flags), __TYPE_SPINLOCK_IRQSAVE, __func__)

#endif /* _COMM_UTIL_VG_LOCK_H_ */
