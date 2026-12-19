// SPDX-License-Identifier: GPL-2.0
/*
 * VOS semaphores (id table) and vk_semaphore (embedded Linux semaphore).
 *
 * The id semaphores follow the algorithm of kernel/locking/semaphore.c: a
 * count and a FIFO list of sleepers, and a signal that finds a sleeper hands
 * the count to the first one. They are kept here because down() and
 * down_timeout() sleep in TASK_UNINTERRUPTIBLE, which puts every task
 * waiting for its next frame into the load average. These sleep in TASK_IDLE.
 *
 * A destroyed id whose semaphore still has sleepers is not reused until
 * they have left, so re-initialising it can never corrupt a wait list;
 * vos_sem_sig() still works on such an id to release them.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/list.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/semaphore.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include <kwrap/semaphore.h>
#include <kwrap/error_no.h>
#include "kwrap_internal.h"
#include "vos_logic.h"

struct vos_sem_waiter {
	struct list_head node;
	struct task_struct *task;
	bool up;		/* vos_sem_sig() gave this sleeper the count */
};

struct vos_sem_cell {
	struct list_head waiters;	/* in arrival order */
	unsigned int count;
	bool used;
	int init_cnt;
	int sleepers;		/* tasks on the list or just taken off it */
	pid_t last_owner;	/* last task that took it, for dumps */
	char name[VOS_SEM_NAME_SIZE];
};

static struct vos_sem_cell *sem_tbl;
static int sem_max;
static int sem_next = 1;
static DEFINE_SPINLOCK(sem_lock);

static struct vos_sem_cell *sem_cell(ID id)
{
	if (!sem_tbl || !vos_id_valid(id, sem_max))
		return NULL;
	return &sem_tbl[id];
}

static bool sem_slot_free(int id, void *ctx)
{
	return !sem_tbl[id].used && !sem_tbl[id].sleepers;
}

int vos_sem_create(ID *p_semid, int init_cnt, char *name)
{
	unsigned long fl;
	int id;

	if (!p_semid) {
		vos_err(rtos_sem_debug_level, "p_semid is NULL\n");
		return -1;
	}
	if (init_cnt < 0)
		init_cnt = 0;

	spin_lock_irqsave(&sem_lock, fl);
	id = sem_tbl ? vos_id_alloc(sem_max, &sem_next, sem_slot_free, NULL) : 0;
	if (id) {
		struct vos_sem_cell *c = &sem_tbl[id];

		INIT_LIST_HEAD(&c->waiters);
		c->count = init_cnt;
		c->used = true;
		c->init_cnt = init_cnt;
		c->last_owner = 0;
		strscpy(c->name, name ? name : "", sizeof(c->name));
	}
	spin_unlock_irqrestore(&sem_lock, fl);

	if (!id) {
		vos_err(rtos_sem_debug_level, "no free semaphore (max_sem_count=%d)\n", sem_max);
		return -1;
	}
	*p_semid = id;
	return 0;
}
EXPORT_SYMBOL(vos_sem_create);

void vos_sem_destroy(ID semid)
{
	struct vos_sem_cell *c = sem_cell(semid);
	unsigned long fl;
	int sleepers;

	if (!c) {
		vos_err(rtos_sem_debug_level, "invalid sem id %d (%s)\n", semid, current->comm);
		return;
	}
	spin_lock_irqsave(&sem_lock, fl);
	c->used = false;
	c->name[0] = '\0';
	sleepers = c->sleepers;
	spin_unlock_irqrestore(&sem_lock, fl);
	if (sleepers)
		vos_warn(rtos_sem_debug_level, "sem %d destroyed with %d waiter(s)\n", semid, sleepers);
}
EXPORT_SYMBOL(vos_sem_destroy);

/*
 * Sleep until vos_sem_sig() hands over the count, the timeout runs out or
 * a signal that state lets through arrives. Called with sem_lock held and
 * interrupts off; a caller that may sleep had them on.
 */
static int sem_sleep(struct vos_sem_cell *c, long state, long timeout)
{
	struct vos_sem_waiter me = { .task = current };
	int ret;

	list_add_tail(&me.node, &c->waiters);
	c->sleepers++;
	for (;;) {
		if (signal_pending_state(state, current)) {
			ret = E_RLWAI;
			break;
		}
		if (timeout <= 0) {
			ret = E_TMOUT;
			break;
		}
		__set_current_state(state);
		spin_unlock_irq(&sem_lock);
		timeout = schedule_timeout(timeout);
		spin_lock_irq(&sem_lock);
		if (me.up) {
			ret = 0;
			break;
		}
	}
	if (!me.up)
		list_del(&me.node);
	c->sleepers--;
	return ret;
}

/*
 * state is the task state to sleep in. timeout_tick < 0: forever;
 * TASK_INTERRUPTIBLE waits ignore the timeout.
 */
int vos_sem_wait_common(ID semid, int timeout_tick, long state)
{
	struct vos_sem_cell *c = sem_cell(semid);
	unsigned long fl;
	int ret = 0;

	if (!c)
		goto bad_id;
	spin_lock_irqsave(&sem_lock, fl);
	if (!c->used) {
		spin_unlock_irqrestore(&sem_lock, fl);
		goto bad_id;
	}
	if (c->count > 0)
		c->count--;
	else
		ret = sem_sleep(c, state,
				state == TASK_INTERRUPTIBLE || timeout_tick < 0 ?
				MAX_SCHEDULE_TIMEOUT : timeout_tick);
	if (!ret)
		c->last_owner = task_pid_nr(current);
	spin_unlock_irqrestore(&sem_lock, fl);
	return ret;

bad_id:
	vos_err(rtos_sem_debug_level, "invalid sem id %d (%s)\n", semid, current->comm);
	return -1;
}

int vos_sem_wait(ID semid)
{
	return vos_sem_wait_common(semid, -1, TASK_IDLE);
}
EXPORT_SYMBOL(vos_sem_wait);

int vos_sem_wait_timeout(ID semid, int timeout_tick)
{
	return vos_sem_wait_common(semid, timeout_tick, TASK_IDLE);
}
EXPORT_SYMBOL(vos_sem_wait_timeout);

int vos_sem_wait_interruptible(ID semid)
{
	return vos_sem_wait_common(semid, -1, TASK_INTERRUPTIBLE);
}
EXPORT_SYMBOL(vos_sem_wait_interruptible);

void vos_sem_sig(ID semid)
{
	struct vos_sem_cell *c = sem_cell(semid);
	unsigned long fl;
	bool ok;

	if (!c)
		goto bad_id;
	spin_lock_irqsave(&sem_lock, fl);
	ok = c->used || c->sleepers;
	if (ok && !list_empty(&c->waiters)) {
		struct vos_sem_waiter *w = list_first_entry(&c->waiters, struct vos_sem_waiter, node);

		list_del(&w->node);
		w->up = true;
		wake_up_process(w->task);
	} else if (ok) {
		c->count++;
	}
	spin_unlock_irqrestore(&sem_lock, fl);
	if (!ok)
		goto bad_id;
	return;

bad_id:
	vos_err(rtos_sem_debug_level, "invalid sem id %d (%s)\n", semid, current->comm);
}
EXPORT_SYMBOL(vos_sem_sig);

char *vos_sem_get_name(ID semid)
{
	struct vos_sem_cell *c = sem_cell(semid);

	if (!c || !c->used) {
		vos_err(rtos_sem_debug_level, "invalid sem id %d\n", semid);
		return NULL;
	}
	return c->name;
}
EXPORT_SYMBOL(vos_sem_get_name);

/* level 0: in-use semaphores with sleepers only; otherwise all in use */
void vos_sem_dump(int (*dump)(const char *fmt, ...), int level)
{
	int id, used = 0;

	if (!dump)
		dump = printk;
	if (!sem_tbl)
		return;

	dump("-------------------------SEMAPHORE--------------------------------\n");
	for (id = 1; id < sem_max; id++) {
		struct vos_sem_cell *c = &sem_tbl[id];
		char name[VOS_SEM_NAME_SIZE];
		unsigned int count;
		int sleepers, init;
		unsigned long fl;
		pid_t owner;
		bool in_use;

		spin_lock_irqsave(&sem_lock, fl);
		in_use = c->used;
		sleepers = c->sleepers;
		init = c->init_cnt;
		count = c->count;
		owner = c->last_owner;
		memcpy(name, c->name, sizeof(name));
		spin_unlock_irqrestore(&sem_lock, fl);
		if (!in_use)
			continue;
		used++;
		if (!level && !sleepers)
			continue;
		dump("Sem[%.3d, %32s] -> count %u/%d waiters %d last owner %d\n",
		     id, name, count, init, sleepers, owner);
	}
	dump("Max sem cnt = %d , used = %d\n", sem_max, used);
}
EXPORT_SYMBOL(vos_sem_dump);

int vos_sem_max_cnt(void)
{
	return sem_max;
}
EXPORT_SYMBOL(vos_sem_max_cnt);

int vos_sem_used_cnt(void)
{
	int id, used = 0;

	for (id = 1; sem_tbl && id < sem_max; id++)
		used += READ_ONCE(sem_tbl[id].used);
	return used;
}
EXPORT_SYMBOL(vos_sem_used_cnt);

int vos_sem_init(unsigned int max)
{
	sem_tbl = vzalloc(array_size(max, sizeof(*sem_tbl)));
	if (!sem_tbl)
		return -ENOMEM;
	sem_max = max;
	return 0;
}

void vos_sem_exit(void)
{
	vfree(sem_tbl);
	sem_tbl = NULL;
	sem_max = 0;
}

/* ---- vk_semaphore ------------------------------------------------------ */

#define VK_SEM_TAG	0x564b534du	/* "VKSM" */

static DEFINE_RAW_SPINLOCK(vk_init_lock);

static struct semaphore *vk_sem(struct vk_semaphore *p)
{
	BUILD_BUG_ON(sizeof(struct semaphore) > sizeof(p->buf));
	BUILD_BUG_ON(sizeof(struct vk_semaphore) != VK_SEMAPHORE_SIZE);
	return (struct semaphore *)p->buf;
}

/* set up a statically defined vk_semaphore on first use */
static struct semaphore *vk_sem_get(struct vk_semaphore *p)
{
	unsigned long fl;

	/* acquire pairs with the release below: tag set => semaphore set up */
	if (smp_load_acquire(&p->init_tag) != VK_SEM_TAG) {
		raw_spin_lock_irqsave(&vk_init_lock, fl);
		if (p->init_tag != VK_SEM_TAG) {
			sema_init(vk_sem(p), p->count);
			/* tag after the semaphore */
			smp_store_release(&p->init_tag, VK_SEM_TAG);
		}
		raw_spin_unlock_irqrestore(&vk_init_lock, fl);
	}
	return vk_sem(p);
}

void vk_sema_init(struct vk_semaphore *p_vksem, int val)
{
	unsigned long fl;

	raw_spin_lock_irqsave(&vk_init_lock, fl);
	p_vksem->count = val;
	sema_init(vk_sem(p_vksem), val);
	/* tag after the semaphore */
	smp_store_release(&p_vksem->init_tag, VK_SEM_TAG);
	raw_spin_unlock_irqrestore(&vk_init_lock, fl);
}
EXPORT_SYMBOL(vk_sema_init);

void vk_down(struct vk_semaphore *p_vksem)
{
	down(vk_sem_get(p_vksem));
}
EXPORT_SYMBOL(vk_down);

int vk_down_interruptible(struct vk_semaphore *p_vksem)
{
	return down_interruptible(vk_sem_get(p_vksem));
}
EXPORT_SYMBOL(vk_down_interruptible);

int vk_down_killable(struct vk_semaphore *p_vksem)
{
	return down_killable(vk_sem_get(p_vksem));
}
EXPORT_SYMBOL(vk_down_killable);

int vk_down_trylock(struct vk_semaphore *p_vksem)
{
	return down_trylock(vk_sem_get(p_vksem));
}
EXPORT_SYMBOL(vk_down_trylock);

int vk_down_timeout(struct vk_semaphore *p_vksem, long jiffies)
{
	return down_timeout(vk_sem_get(p_vksem), jiffies);
}
EXPORT_SYMBOL(vk_down_timeout);

void vk_up(struct vk_semaphore *p_vksem)
{
	up(vk_sem_get(p_vksem));
}
EXPORT_SYMBOL(vk_up);
