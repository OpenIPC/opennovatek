/* SPDX-License-Identifier: GPL-2.0 */
/*
 * vk_spinlock_t: a Linux spinlock in a fixed-size (96 byte) container, so
 * that module binaries do not depend on the kernel's spinlock_t layout. A
 * statically defined lock (VK_DEFINE_SPINLOCK, or zeroed memory) is set up
 * on first use.
 */
#ifndef _VOS_SPINLOCK_H_
#define _VOS_SPINLOCK_H_

#include <kwrap/nvt_type.h>

#if defined(__KERNEL__)
#define VK_SPIN_BUF_SZ	22

typedef struct vk_spinlock {
	unsigned long long init_tag;
	unsigned int buf[VK_SPIN_BUF_SZ];
} vk_spinlock_t;
#define VK_SPINLOCK_SIZE	96

#define __VK_SPIN_LOCK_INITIALIZER(lock)	{ .init_tag = 0, .buf = { 0 } }
#define __VK_SPIN_LOCK_UNLOCKED(lock)		__VK_SPIN_LOCK_INITIALIZER(lock)
#define VK_DEFINE_SPINLOCK(x)	vk_spinlock_t x = __VK_SPIN_LOCK_UNLOCKED(x)

/* used through the vk_spin_lock_irqsave*() macros */
unsigned long _vk_raw_spin_lock_irqsave(vk_spinlock_t *p_voslock);
unsigned long _vk_raw_spin_lock_irqsave_nested(vk_spinlock_t *p_voslock, int subclass);

void vk_spin_lock_init(vk_spinlock_t *p_voslock);
void vk_spin_unlock_irqrestore(vk_spinlock_t *p_voslock, unsigned long flags);

#define vk_spin_lock_irqsave(p_voslock, flags) do { \
	flags = _vk_raw_spin_lock_irqsave(p_voslock); \
} while (0)
#define vk_spin_lock_irqsave_nested(p_voslock, flags, subclass) do { \
	flags = _vk_raw_spin_lock_irqsave_nested(p_voslock, subclass); \
} while (0)

void vk_spin_lock(vk_spinlock_t *p_voslock);
void vk_spin_lock_bh(vk_spinlock_t *p_voslock);
void vk_spin_lock_irq(vk_spinlock_t *p_voslock);
void vk_spin_unlock(vk_spinlock_t *p_voslock);
void vk_spin_unlock_bh(vk_spinlock_t *p_voslock);
void vk_spin_unlock_irq(vk_spinlock_t *p_voslock);
/* debug aid; lock tracking is not built in, so this only says so */
void vk_spin_dump_list(void);
#endif

#endif /* _VOS_SPINLOCK_H_ */
