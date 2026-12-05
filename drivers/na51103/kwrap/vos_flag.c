// SPDX-License-Identifier: GPL-2.0
/*
 * VOS event flags.
 *
 * A fixed table of max_flag_count cells; id 0 is never used. Each cell has
 * its own lock and wait queue, both set up once at load time so that a
 * cell can be destroyed and re-created while late waiters are still
 * leaving it. A generation number tells those waiters that the flag they
 * waited for is gone (E_DLT).
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <kwrap/flag.h>
#include "kwrap_internal.h"
#include "vos_logic.h"

struct vos_flag_waiter {
	struct list_head node;
	pid_t pid;
	char comm[TASK_COMM_LEN];
	FLGPTN waiptn;
	UINT wfmode;
};

struct vos_flag_cell {
	spinlock_t lock;
	wait_queue_head_t wq;
	struct list_head waiters;
	bool used;
	u32 gen;
	FLGPTN pattern;
	char name[VOS_FLAG_NAME_SIZE];
};

static struct vos_flag_cell *flag_tbl;
static int flag_max;
static int flag_next = 1;
static DEFINE_SPINLOCK(flag_alloc_lock);

static struct vos_flag_cell *flag_cell(ID id)
{
	if (!flag_tbl || !vos_id_valid(id, flag_max))
		return NULL;
	return &flag_tbl[id];
}

static bool flag_slot_free(int id, void *ctx)
{
	return !flag_tbl[id].used;
}

ER vos_flag_create(ID *p_flgid, T_CFLG *pk_cflg, char *name)
{
	struct vos_flag_cell *c;
	unsigned long fl;
	int id;

	if (!p_flgid) {
		vos_err(rtos_flag_debug_level, "p_flgid is NULL\n");
		return E_PAR;
	}

	spin_lock(&flag_alloc_lock);
	id = flag_tbl ? vos_id_alloc(flag_max, &flag_next, flag_slot_free, NULL) : 0;
	if (id) {
		c = &flag_tbl[id];
		spin_lock_irqsave(&c->lock, fl);
		c->used = true;
		c->gen++;
		c->pattern = pk_cflg ? pk_cflg->iflgptn : 0;
		strscpy(c->name, name ? name : "", sizeof(c->name));
		spin_unlock_irqrestore(&c->lock, fl);
	}
	spin_unlock(&flag_alloc_lock);

	if (!id) {
		*p_flgid = 0;
		vos_err(rtos_flag_debug_level, "no free flag (max_flag_count=%d)\n", flag_max);
		return E_ID;
	}
	*p_flgid = id;
	vos_trace(rtos_flag_debug_level, "flag %d %s\n", id, name);
	return E_OK;
}
EXPORT_SYMBOL(vos_flag_create);

ER vos_flag_destroy(ID flgid)
{
	struct vos_flag_cell *c = flag_cell(flgid);
	unsigned long fl;
	bool was_used;

	if (!c)
		goto bad_id;
	spin_lock_irqsave(&c->lock, fl);
	was_used = c->used;
	c->used = false;
	c->gen++;
	c->pattern = 0;
	c->name[0] = '\0';
	spin_unlock_irqrestore(&c->lock, fl);
	if (!was_used)
		goto bad_id;
	/* anybody still waiting returns E_DLT */
	wake_up_all(&c->wq);
	return E_OK;

bad_id:
	vos_err(rtos_flag_debug_level, "invalid flag id %d (%s)\n", flgid, current->comm);
	return E_ID;
}
EXPORT_SYMBOL(vos_flag_destroy);

ER vos_flag_set(ID flgid, FLGPTN setptn)
{
	struct vos_flag_cell *c = flag_cell(flgid);
	unsigned long fl;

	if (!c)
		goto bad_id;
	spin_lock_irqsave(&c->lock, fl);
	if (!c->used) {
		spin_unlock_irqrestore(&c->lock, fl);
		goto bad_id;
	}
	c->pattern |= setptn;
	spin_unlock_irqrestore(&c->lock, fl);
	wake_up_all(&c->wq);
	return E_OK;

bad_id:
	vos_err(rtos_flag_debug_level, "invalid flag id %d (%s)\n", flgid, current->comm);
	return E_ID;
}
EXPORT_SYMBOL(vos_flag_set);

ER vos_flag_clr(ID flgid, FLGPTN clrptn)
{
	struct vos_flag_cell *c = flag_cell(flgid);
	unsigned long fl;
	ER ret = E_OK;

	if (!c)
		goto bad_id;
	spin_lock_irqsave(&c->lock, fl);
	if (c->used)
		c->pattern &= ~clrptn;
	else
		ret = E_ID;
	spin_unlock_irqrestore(&c->lock, fl);
	if (ret == E_OK)
		return E_OK;

bad_id:
	vos_err(rtos_flag_debug_level, "invalid flag id %d (%s)\n", flgid, current->comm);
	return E_ID;
}
EXPORT_SYMBOL(vos_flag_clr);

FLGPTN vos_flag_chk(ID flgid, FLGPTN chkptn)
{
	struct vos_flag_cell *c = flag_cell(flgid);
	unsigned long fl;
	FLGPTN v = 0;

	if (!c) {
		vos_err(rtos_flag_debug_level, "invalid flag id %d (%s)\n", flgid, current->comm);
		return 0;
	}
	spin_lock_irqsave(&c->lock, fl);
	if (c->used)
		v = c->pattern & chkptn;
	spin_unlock_irqrestore(&c->lock, fl);
	return v;
}
EXPORT_SYMBOL(vos_flag_chk);

char *vos_flag_get_name(ID flgid)
{
	struct vos_flag_cell *c = flag_cell(flgid);

	if (!c || !c->used) {
		vos_err(rtos_flag_debug_level, "invalid flag id %d\n", flgid);
		return NULL;
	}
	return c->name;
}
EXPORT_SYMBOL(vos_flag_get_name);

/*
 * timeout_tick: < 0 forever, 0 poll, > 0 jiffies.
 * Uninterruptible waits sleep in TASK_IDLE: like the vendor's they ignore
 * signals, but they do not count as load.
 */
ER vos_flag_wait_common(PFLGPTN p_flgptn, ID flgid, FLGPTN waiptn, UINT wfmode,
			int timeout_tick, bool interruptible)
{
	struct vos_flag_cell *c = flag_cell(flgid);
	struct vos_flag_waiter me;
	long remain = timeout_tick < 0 ? MAX_SCHEDULE_TIMEOUT : timeout_tick;
	bool queued = false;
	unsigned long fl;
	FLGPTN seen = 0;
	DEFINE_WAIT(w);
	ER ret;
	u32 gen;

	if (!c) {
		vos_err(rtos_flag_debug_level, "invalid flag id %d (%s)\n", flgid, current->comm);
		return E_ID;
	}
	if (!waiptn)
		return E_PAR;

	me.pid = task_pid_nr(current);
	get_task_comm(me.comm, current);
	me.waiptn = waiptn;
	me.wfmode = wfmode;

	spin_lock_irqsave(&c->lock, fl);
	if (!c->used) {
		spin_unlock_irqrestore(&c->lock, fl);
		vos_err(rtos_flag_debug_level, "flag id %d not created (%s)\n", flgid, current->comm);
		return E_ID;
	}
	gen = c->gen;
	spin_unlock_irqrestore(&c->lock, fl);

	for (;;) {
		prepare_to_wait(&c->wq, &w, interruptible ? TASK_INTERRUPTIBLE : TASK_IDLE);

		spin_lock_irqsave(&c->lock, fl);
		if (c->gen != gen) {
			ret = E_DLT;
		} else if (vos_flag_met(c->pattern, waiptn, wfmode)) {
			seen = vos_flag_take(&c->pattern, waiptn, wfmode);
			ret = E_OK;
		} else {
			ret = 1;	/* keep waiting */
			if (!queued) {
				list_add_tail(&me.node, &c->waiters);
				queued = true;
			}
		}
		if (ret <= 0 && queued) {
			list_del(&me.node);
			queued = false;
		}
		spin_unlock_irqrestore(&c->lock, fl);
		if (ret <= 0)
			break;

		if (interruptible && signal_pending(current))
			ret = E_RLWAI;
		else if (!remain)
			ret = E_TMOUT;
		if (ret <= 0)
			break;
		remain = schedule_timeout(remain);
	}
	finish_wait(&c->wq, &w);

	if (queued) {
		spin_lock_irqsave(&c->lock, fl);
		list_del(&me.node);
		spin_unlock_irqrestore(&c->lock, fl);
	}
	if (ret == E_OK && p_flgptn)
		*p_flgptn = seen;
	return ret;
}

ER vos_flag_wait(PFLGPTN p_flgptn, ID flgid, FLGPTN waiptn, UINT wfmode)
{
	return vos_flag_wait_common(p_flgptn, flgid, waiptn, wfmode, -1, false);
}
EXPORT_SYMBOL(vos_flag_wait);

ER vos_flag_wait_timeout(PFLGPTN p_flgptn, ID flgid, FLGPTN waiptn, UINT wfmode, int timeout_tick)
{
	return vos_flag_wait_common(p_flgptn, flgid, waiptn, wfmode, timeout_tick, false);
}
EXPORT_SYMBOL(vos_flag_wait_timeout);

ER vos_flag_wait_interruptible(PFLGPTN p_flgptn, ID flgid, FLGPTN waiptn, UINT wfmode)
{
	return vos_flag_wait_common(p_flgptn, flgid, waiptn, wfmode, -1, true);
}
EXPORT_SYMBOL(vos_flag_wait_interruptible);

#define DUMP_WAITERS	8

struct flag_snap {
	FLGPTN pattern;
	char name[VOS_FLAG_NAME_SIZE];
	int nwait;
	struct vos_flag_waiter w[DUMP_WAITERS];
};

void vos_flag_dump(int (*dump)(const char *fmt, ...))
{
	struct flag_snap *s;
	int id, used = 0, i;

	if (!dump)
		dump = printk;
	s = kmalloc(sizeof(*s), GFP_KERNEL);
	if (!s || !flag_tbl) {
		kfree(s);
		return;
	}

	dump("-------------------------FLAG-------------------------------------\n");
	for (id = 1; id < flag_max; id++) {
		struct vos_flag_cell *c = &flag_tbl[id];
		struct vos_flag_waiter *wt;
		unsigned long fl;

		spin_lock_irqsave(&c->lock, fl);
		if (!c->used) {
			spin_unlock_irqrestore(&c->lock, fl);
			continue;
		}
		s->pattern = c->pattern;
		memcpy(s->name, c->name, sizeof(s->name));
		s->nwait = 0;
		list_for_each_entry(wt, &c->waiters, node) {
			if (s->nwait < DUMP_WAITERS)
				s->w[s->nwait] = *wt;
			s->nwait++;
		}
		spin_unlock_irqrestore(&c->lock, fl);

		used++;
		dump("Flag[%.3d, %32s] ->   Flags: 0x%.8X\n", id, s->name, s->pattern);
		for (i = 0; i < s->nwait && i < DUMP_WAITERS; i++)
			dump("  Task[%d, %s] waits %s%s0x%.8X\n", s->w[i].pid, s->w[i].comm,
			     s->w[i].wfmode & TWF_ORW ? "OR " : "AND ",
			     s->w[i].wfmode & TWF_CLR ? "CLEAR " : "", s->w[i].waiptn);
		if (s->nwait > DUMP_WAITERS)
			dump("  ... %d waiters in all\n", s->nwait);
	}
	dump("Max flag cnt = %d , used = %d\n", flag_max, used);
	kfree(s);
}
EXPORT_SYMBOL(vos_flag_dump);

/* table size, as the vendor reports it (id 0 is never handed out) */
int vos_flag_max_cnt(void)
{
	return flag_max;
}
EXPORT_SYMBOL(vos_flag_max_cnt);

int vos_flag_used_cnt(void)
{
	int id, used = 0;

	for (id = 1; flag_tbl && id < flag_max; id++)
		used += READ_ONCE(flag_tbl[id].used);
	return used;
}
EXPORT_SYMBOL(vos_flag_used_cnt);

int vos_flag_init(unsigned int max)
{
	int i;

	flag_tbl = vzalloc(array_size(max, sizeof(*flag_tbl)));
	if (!flag_tbl)
		return -ENOMEM;
	flag_max = max;
	for (i = 0; i < flag_max; i++) {
		spin_lock_init(&flag_tbl[i].lock);
		init_waitqueue_head(&flag_tbl[i].wq);
		INIT_LIST_HEAD(&flag_tbl[i].waiters);
	}
	return 0;
}

void vos_flag_exit(void)
{
	vfree(flag_tbl);
	flag_tbl = NULL;
	flag_max = 0;
}
