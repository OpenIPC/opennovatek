// SPDX-License-Identifier: GPL-2.0
/*
 * vk_spinlock_t: spinlock_t inside a fixed-size container (96 bytes, 64 on
 * NA51089). The first two words are a tag that says whether the embedded
 * lock, which follows them, has been set up; a zeroed
 * (statically defined) lock is initialised on first lock, under a global
 * raw lock so that two CPUs cannot both do it.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/spinlock.h>
#include <kwrap/spinlock.h>
#include "kwrap_internal.h"

#define VK_SPIN_TAG_LO	0x4e50534bu	/* "KSPN" */
#define VK_SPIN_TAG_HI	0x4b56534cu

static DEFINE_RAW_SPINLOCK(vk_spin_init_lock);

static u32 *tag_words(vk_spinlock_t *l)
{
	return (u32 *)l;
}

static spinlock_t *raw_lock_of(vk_spinlock_t *l)
{
	BUILD_BUG_ON(sizeof(spinlock_t) > sizeof(*l) - 2 * sizeof(u32));
	BUILD_BUG_ON(sizeof(vk_spinlock_t) != VK_SPINLOCK_SIZE);
	return (spinlock_t *)(tag_words(l) + 2);
}

/* pairs with the release in vk_spin_setup(): the lock is set up before the tag */
static bool vk_spin_ready(vk_spinlock_t *l)
{
	return smp_load_acquire(&tag_words(l)[0]) == VK_SPIN_TAG_LO &&
	       tag_words(l)[1] == VK_SPIN_TAG_HI;
}

static void vk_spin_setup(vk_spinlock_t *l, bool force)
{
	unsigned long fl;

	raw_spin_lock_irqsave(&vk_spin_init_lock, fl);
	if (force || !vk_spin_ready(l)) {
		spin_lock_init(raw_lock_of(l));
		tag_words(l)[1] = VK_SPIN_TAG_HI;
		/* publish the tag only after the lock and the high word */
		smp_store_release(&tag_words(l)[0], VK_SPIN_TAG_LO);
	}
	raw_spin_unlock_irqrestore(&vk_spin_init_lock, fl);
}

static spinlock_t *vk_spin_get(vk_spinlock_t *l)
{
	if (unlikely(!vk_spin_ready(l)))
		vk_spin_setup(l, false);
	return raw_lock_of(l);
}

/* unlock of a lock that was never locked or set up: complain, do nothing */
static spinlock_t *vk_spin_held(vk_spinlock_t *l)
{
	if (likely(vk_spin_ready(l)))
		return raw_lock_of(l);
	if (rtos_spinlock_debug_level)
		pr_err("vk_spin: unlock of uninitialised lock %p\n", l);
	return NULL;
}

void vk_spin_lock_init(vk_spinlock_t *p_voslock)
{
	vk_spin_setup(p_voslock, true);
}
EXPORT_SYMBOL(vk_spin_lock_init);

unsigned long _vk_raw_spin_lock_irqsave(vk_spinlock_t *p_voslock)
{
	unsigned long flags;

	spin_lock_irqsave(vk_spin_get(p_voslock), flags);
	return flags;
}
EXPORT_SYMBOL(_vk_raw_spin_lock_irqsave);

unsigned long _vk_raw_spin_lock_irqsave_nested(vk_spinlock_t *p_voslock, int subclass)
{
	unsigned long flags;

	spin_lock_irqsave_nested(vk_spin_get(p_voslock), flags, subclass);
	return flags;
}
EXPORT_SYMBOL(_vk_raw_spin_lock_irqsave_nested);

void vk_spin_unlock_irqrestore(vk_spinlock_t *p_voslock, unsigned long flags)
{
	spinlock_t *l = vk_spin_held(p_voslock);

	if (l)
		spin_unlock_irqrestore(l, flags);
}
EXPORT_SYMBOL(vk_spin_unlock_irqrestore);

void vk_spin_lock(vk_spinlock_t *p_voslock)
{
	spin_lock(vk_spin_get(p_voslock));
}
EXPORT_SYMBOL(vk_spin_lock);

void vk_spin_lock_bh(vk_spinlock_t *p_voslock)
{
	spin_lock_bh(vk_spin_get(p_voslock));
}
EXPORT_SYMBOL(vk_spin_lock_bh);

void vk_spin_lock_irq(vk_spinlock_t *p_voslock)
{
	spin_lock_irq(vk_spin_get(p_voslock));
}
EXPORT_SYMBOL(vk_spin_lock_irq);

void vk_spin_unlock(vk_spinlock_t *p_voslock)
{
	spinlock_t *l = vk_spin_held(p_voslock);

	if (l)
		spin_unlock(l);
}
EXPORT_SYMBOL(vk_spin_unlock);

void vk_spin_unlock_bh(vk_spinlock_t *p_voslock)
{
	spinlock_t *l = vk_spin_held(p_voslock);

	if (l)
		spin_unlock_bh(l);
}
EXPORT_SYMBOL(vk_spin_unlock_bh);

void vk_spin_unlock_irq(vk_spinlock_t *p_voslock)
{
	spinlock_t *l = vk_spin_held(p_voslock);

	if (l)
		spin_unlock_irq(l);
}
EXPORT_SYMBOL(vk_spin_unlock_irq);

void vk_spin_dump_list(void)
{
	pr_info("vk_spin: lock tracking is not built in; use lockdep\n");
}
EXPORT_SYMBOL(vk_spin_dump_list);
