// SPDX-License-Identifier: GPL-2.0
/*
 * VOS tasks and the user-space task registry.
 *
 * Kernel tasks are kthreads; the table keeps a task_struct reference for
 * each one created by vos_task_create() until vos_task_destroy() (which
 * stops the thread) or vos_task_return() (the thread leaving by itself)
 * releases the cell, whichever comes first.
 *
 * User-space tasks (pthreads of the HDAL library) only have bookkeeping
 * cells here, filled through /dev/nvt_vos; they are referred to by pid.
 */
#include <linux/kernel.h>
#include <linux/delay.h>
#include <linux/kthread.h>
#include <linux/interrupt.h>
#include <linux/capability.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/sched.h>
#include <linux/sched/debug.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/user_namespace.h>
#include <linux/vmalloc.h>
#include <uapi/linux/sched/types.h>
#include <kwrap/task.h>
#include <kwrap/util.h>
#include "kwrap_internal.h"
#include "vos_logic.h"

struct vos_task_cell {
	bool used;
	bool user;			/* registered from user space */
	struct task_struct *task;	/* kernel task, referenced */
	pid_t pid;			/* user task, after REG_N_RUN */
	pid_t owner;			/* user task: tgid that registered it */
	unsigned long pthread_id;
	int prio;
	char name[VOS_TASK_NAME_SIZE];
	void *user_fp;
	void *user_parm;
	int user_stksize;
};

static struct vos_task_cell *task_tbl;
static int task_max;
static int task_next = 1;
static DEFINE_SPINLOCK(vtask_lock);

static bool task_slot_free(int id, void *ctx)
{
	return !task_tbl[id].used;
}

/* reserve a cell; returns the id or 0. Caller holds vtask_lock. */
static int task_cell_alloc(bool user)
{
	int id = task_tbl ? vos_id_alloc(task_max, &task_next, task_slot_free, NULL) : 0;

	if (id) {
		memset(&task_tbl[id], 0, sizeof(task_tbl[id]));
		task_tbl[id].used = true;
		task_tbl[id].user = user;
	}
	return id;
}

/* kernel cell of a task, or 0. Caller holds vtask_lock. */
static int task_find(const struct task_struct *t)
{
	int id;

	if (!t || !task_tbl)
		return 0;
	for (id = 1; id < task_max; id++)
		if (task_tbl[id].used && !task_tbl[id].user && task_tbl[id].task == t)
			return id;
	return 0;
}

static bool prio_valid(int prio)
{
	return prio >= VK_TASK_HIGHEST_PRIORITY && prio <= VK_TASK_LOWEST_PRIORITY;
}

/* VOS priority 1..30 -> SCHED_RR 98..69 */
static int task_apply_prio(struct task_struct *t, int prio)
{
	struct sched_attr attr = {
		.size = sizeof(attr),
		.sched_policy = SCHED_RR,
		.sched_priority = 99 - prio,
	};

	return sched_setattr_nocheck(t, &attr);
}

VK_TASK_HANDLE vos_task_create(void *fp, void *parm, const char name[], int priority, int stksize)
{
	int (*fn)(void *) = fp;
	struct task_struct *t;
	unsigned long fl;
	int id;

	if (!fp) {
		vos_err(rtos_task_debug_level, "no thread function\n");
		return NULL;
	}
	if (priority && !prio_valid(priority)) {
		vos_err(rtos_task_debug_level, "priority %d outside %d..%d\n", priority,
			VK_TASK_HIGHEST_PRIORITY, VK_TASK_LOWEST_PRIORITY);
		return NULL;
	}

	spin_lock_irqsave(&vtask_lock, fl);
	id = task_cell_alloc(false);
	spin_unlock_irqrestore(&vtask_lock, fl);
	if (!id) {
		vos_err(rtos_task_debug_level, "no free task cell (max_task_count=%d)\n", task_max);
		return NULL;
	}

	t = kthread_create(fn, parm, "%s", name ? name : "vos_task");
	if (IS_ERR(t)) {
		vos_err(rtos_task_debug_level, "kthread_create(%s) failed %ld\n", name, PTR_ERR(t));
		spin_lock_irqsave(&vtask_lock, fl);
		task_tbl[id].used = false;
		spin_unlock_irqrestore(&vtask_lock, fl);
		return NULL;
	}
	get_task_struct(t);

	spin_lock_irqsave(&vtask_lock, fl);
	task_tbl[id].task = t;
	task_tbl[id].pid = task_pid_nr(t);
	task_tbl[id].prio = priority;
	strscpy(task_tbl[id].name, name ? name : "vos_task", sizeof(task_tbl[id].name));
	spin_unlock_irqrestore(&vtask_lock, fl);

	if (priority && task_apply_prio(t, priority))
		vos_err(rtos_task_debug_level, "cannot set priority %d on %s\n", priority, name);
	return t;
}
EXPORT_SYMBOL(vos_task_create);

/* drop the cell of t; true if there was one (its reference is the caller's now) */
static bool task_release(struct task_struct *t)
{
	unsigned long fl;
	int id;

	spin_lock_irqsave(&vtask_lock, fl);
	id = task_find(t);
	if (id)
		task_tbl[id].used = false;
	spin_unlock_irqrestore(&vtask_lock, fl);
	return id != 0;
}

void vos_task_destroy(VK_TASK_HANDLE task_hdl)
{
	if (!task_release(task_hdl)) {
		vos_warn(rtos_task_debug_level, "task %p is not a running VOS task\n", task_hdl);
		return;
	}
	kthread_stop(task_hdl);
	put_task_struct(task_hdl);
}
EXPORT_SYMBOL(vos_task_destroy);

void vos_task_enter(void)
{
}
EXPORT_SYMBOL(vos_task_enter);

int vos_task_return(int rtn_val)
{
	/* the reference is only dropped here, while the thread is still alive */
	if (task_release(current))
		put_task_struct(current);
	return rtn_val;
}
EXPORT_SYMBOL(vos_task_return);

int vos_task_resume(VK_TASK_HANDLE task_hdl)
{
	if (!task_hdl) {
		vos_err(rtos_task_debug_level, "NULL task\n");
		return -1;
	}
	wake_up_process(task_hdl);
	return 0;
}
EXPORT_SYMBOL(vos_task_resume);

void vos_task_set_priority(VK_TASK_HANDLE task_hdl, int priority)
{
	unsigned long fl;
	int id;

	if (!task_hdl || !prio_valid(priority)) {
		vos_err(rtos_task_debug_level, "task %p priority %d (valid %d..%d)\n", task_hdl,
			priority, VK_TASK_HIGHEST_PRIORITY, VK_TASK_LOWEST_PRIORITY);
		return;
	}
	if (task_apply_prio(task_hdl, priority)) {
		vos_err(rtos_task_debug_level, "cannot set priority %d\n", priority);
		return;
	}
	spin_lock_irqsave(&vtask_lock, fl);
	id = task_find(task_hdl);
	if (id)
		task_tbl[id].prio = priority;
	spin_unlock_irqrestore(&vtask_lock, fl);
}
EXPORT_SYMBOL(vos_task_set_priority);

VK_TASK_HANDLE vos_task_get_handle(void)
{
	return current;
}
EXPORT_SYMBOL(vos_task_get_handle);

int vos_task_get_tid(void)
{
	return task_pid_nr(current);
}
EXPORT_SYMBOL(vos_task_get_tid);

/* only tasks we hold a reference to (or the caller itself) are looked at */
BOOL vos_task_chk_hdl_valid(VK_TASK_HANDLE task_hdl)
{
	unsigned long fl;
	bool ok;

	if (!task_hdl)
		return FALSE;
	if (task_hdl == current)
		return TRUE;
	spin_lock_irqsave(&vtask_lock, fl);
	ok = task_find(task_hdl) != 0;
	spin_unlock_irqrestore(&vtask_lock, fl);
	return ok;
}
EXPORT_SYMBOL(vos_task_chk_hdl_valid);

int vos_task_get_name(VK_TASK_HANDLE task_hdl, char *name, unsigned int len)
{
	char comm[TASK_COMM_LEN];

	if (!name || !len || !vos_task_chk_hdl_valid(task_hdl))
		return -1;
	get_task_comm(comm, task_hdl);
	strscpy(name, comm, len);
	return 0;
}
EXPORT_SYMBOL(vos_task_get_name);

void vos_task_delay_ms(int ms)
{
	vos_util_delay_ms(ms);
}
EXPORT_SYMBOL(vos_task_delay_ms);

int vos_task_should_stop(void)
{
	return kthread_should_stop();
}
EXPORT_SYMBOL(vos_task_should_stop);

int vos_task_max_cnt(void)
{
	return task_max;
}
EXPORT_SYMBOL(vos_task_max_cnt);

int vos_task_used_cnt(void)
{
	int id, used = 0;

	for (id = 1; task_tbl && id < task_max; id++)
		used += READ_ONCE(task_tbl[id].used);
	return used;
}
EXPORT_SYMBOL(vos_task_used_cnt);

void vos_task_dump_table(vos_dump_fn dump)
{
	int id, used = 0;

	dump("-------------------------TASK-------------------------------------\n");
	dump(" id  kind     pid  prio  name\n");
	for (id = 1; task_tbl && id < task_max; id++) {
		struct vos_task_cell c;
		unsigned long fl;

		spin_lock_irqsave(&vtask_lock, fl);
		c = task_tbl[id];
		spin_unlock_irqrestore(&vtask_lock, fl);
		if (!c.used)
			continue;
		used++;
		dump("%3d  %s %7d  %4d  %s\n", id, c.user ? "user  " : "kernel", c.pid, c.prio,
		     c.name);
	}
	dump("Max task cnt = %d , used = %d\n", task_max, used);
}

void vos_task_dump(int (*dump)(const char *fmt, ...))
{
	vos_task_dump_table(dump ? dump : printk);
}
EXPORT_SYMBOL(vos_task_dump);

void vos_task_dump_by_tskhdl(int (*dump)(const char *fmt, ...), VK_TASK_HANDLE task_hdl)
{
	char comm[TASK_COMM_LEN];

	if (!dump)
		dump = printk;
	if (!vos_task_chk_hdl_valid(task_hdl)) {
		dump("task %p: not a VOS task\n", task_hdl);
		return;
	}
	get_task_comm(comm, task_hdl);
	dump("task %s pid %d policy %u prio %d\n", comm, task_pid_nr(task_hdl),
	     task_hdl->policy, task_hdl->prio);
	sched_show_task(task_hdl);
}
EXPORT_SYMBOL(vos_task_dump_by_tskhdl);

/* ---- user-space task registry (/dev/nvt_vos) --------------------------- */

static struct vos_task_cell *utask_cell(int id)
{
	if (!task_tbl || !vos_id_valid(id, task_max) || !task_tbl[id].used || !task_tbl[id].user)
		return NULL;
	return &task_tbl[id];
}

/* may renice any task; asked before taking vtask_lock */
static bool utask_priv(void)
{
	return ns_capable_noaudit(&init_user_ns, CAP_SYS_NICE);
}

/*
 * A registration may be changed only by the process that made it, unless
 * the caller is utask_priv(). Caller holds vtask_lock.
 */
static struct vos_task_cell *utask_cell_owned(int id, bool priv)
{
	struct vos_task_cell *c = utask_cell(id);

	if (c && !priv && c->owner != task_tgid_nr(current))
		return NULL;
	return c;
}

/* pthread_t values are per process: match only the caller's registrations */
static bool utask_mine(int id, unsigned long pthread_id)
{
	return utask_cell(id) && task_tbl[id].pthread_id == pthread_id &&
	       task_tbl[id].owner == task_tgid_nr(current);
}

/*
 * nice for a user task: VOS 1 -> -20 ... VOS 30 -> 9. The thread id was
 * checked when it was bound, but the thread may have exited and its id gone
 * to another thread since. Unless priv, the thread found now must still be
 * in the caller's process, and a raise is limited by RLIMIT_NICE as it is
 * for setpriority(2).
 */
static int utask_apply_prio(pid_t pid, int prio, bool priv)
{
	struct task_struct *t;
	struct pid *p;
	int nice = prio - 21, ret = 0;

	if (!pid || !prio_valid(prio))
		return 0;
	p = find_get_pid(pid);
	t = p ? get_pid_task(p, PIDTYPE_PID) : NULL;
	put_pid(p);
	if (!t)
		return 0;
	if (!priv && (!same_thread_group(t, current) ||
		      (nice < task_nice(t) &&
		       nice_to_rlimit(nice) > task_rlimit(t, RLIMIT_NICE))))
		ret = -EPERM;
	else
		set_user_nice(t, nice);
	put_task_struct(t);
	return ret;
}

/* a thread the caller may bind to a registration: its own, or any if priv */
static int utask_check_thread(pid_t pid, bool priv)
{
	struct task_struct *t;
	struct pid *p;
	int ret = 0;

	p = find_get_pid(pid);
	t = p ? get_pid_task(p, PIDTYPE_PID) : NULL;
	put_pid(p);
	if (!t)
		return -EINVAL;
	if (!priv && !same_thread_group(t, current))
		ret = -EPERM;
	put_task_struct(t);
	return ret;
}

int vos_utask_set_uinfo(VOS_TASK_IOARG_UINFO *arg)
{
	struct vos_task_cell *c;
	unsigned long fl;
	int id;

	spin_lock_irqsave(&vtask_lock, fl);
	id = task_cell_alloc(true);
	if (id) {
		c = &task_tbl[id];
		c->prio = arg->vos_prio;
		c->owner = task_tgid_nr(current);
		strscpy(c->name, arg->name, sizeof(c->name));
		c->user_fp = arg->user_fp;
		c->user_parm = arg->user_parm;
		c->user_stksize = arg->user_stksize;
	}
	spin_unlock_irqrestore(&vtask_lock, fl);
	if (!id) {
		vos_err(rtos_task_debug_level, "no free task cell for %s\n", arg->name);
		return -ENOMEM;
	}
	arg->drv_task_id = id;
	return 0;
}

int vos_utask_get_uinfo(VOS_TASK_IOARG_UINFO *arg)
{
	struct vos_task_cell *c;
	bool priv = utask_priv();
	unsigned long fl;
	int ret = -EINVAL;

	spin_lock_irqsave(&vtask_lock, fl);
	c = utask_cell_owned(arg->drv_task_id, priv);
	if (c) {
		arg->vos_prio = c->prio;
		memcpy(arg->name, c->name, sizeof(arg->name));
		arg->user_fp = c->user_fp;
		arg->user_parm = c->user_parm;
		arg->user_stksize = c->user_stksize;
		ret = 0;
	}
	spin_unlock_irqrestore(&vtask_lock, fl);
	return ret;
}

int vos_utask_reg_n_run(VOS_TASK_IOARG_REG_N_RUN *arg)
{
	struct vos_task_cell *c;
	bool priv = utask_priv();
	unsigned long fl;
	int prio = 0, ret = -EINVAL;
	pid_t pid = arg->tid;

	ret = utask_check_thread(pid, priv);
	if (ret) {
		vos_err(rtos_task_debug_level, "thread %d: %s\n", pid,
			ret == -EPERM ? "not the caller's" : "not found");
		return ret;
	}
	ret = -EINVAL;

	spin_lock_irqsave(&vtask_lock, fl);
	c = utask_cell_owned(arg->drv_task_id, priv);
	if (c) {
		c->pid = pid;
		c->pthread_id = arg->pthread_id;
		prio = c->prio;
		memcpy(arg->name, c->name, sizeof(arg->name));
		arg->vos_prio = c->prio;
		arg->user_fp = c->user_fp;
		arg->user_parm = c->user_parm;
		ret = 0;
	}
	spin_unlock_irqrestore(&vtask_lock, fl);
	/* a priority the caller may not set leaves the thread at its nice */
	if (!ret && utask_apply_prio(pid, prio, priv))
		vos_err(rtos_task_debug_level, "thread %d: priority %d not permitted\n", pid, prio);
	return ret;
}

int vos_utask_destroy(VOS_TASK_IOARG *arg)
{
	struct vos_task_cell *c;
	bool priv = utask_priv();
	unsigned long fl;
	int ret = -EINVAL;

	spin_lock_irqsave(&vtask_lock, fl);
	c = utask_cell_owned(arg->drv_task_id, priv);
	if (c) {
		arg->pthread_id = c->pthread_id;
		c->used = false;
		ret = 0;
	}
	spin_unlock_irqrestore(&vtask_lock, fl);
	return ret;
}

int vos_utask_return(VOS_TASK_IOARG *arg)
{
	unsigned long fl;
	int id, ret = -EINVAL;

	if (!arg->pthread_id)
		return -EINVAL;
	spin_lock_irqsave(&vtask_lock, fl);
	for (id = 1; task_tbl && id < task_max; id++) {
		if (utask_mine(id, arg->pthread_id)) {
			task_tbl[id].used = false;
			ret = 0;
			break;
		}
	}
	spin_unlock_irqrestore(&vtask_lock, fl);
	return ret;
}

int vos_utask_resume(VOS_TASK_IOARG *arg)
{
	struct vos_task_cell *c;
	bool priv = utask_priv();
	unsigned long fl;
	int ret = -EINVAL;

	spin_lock_irqsave(&vtask_lock, fl);
	c = utask_cell_owned(arg->drv_task_id, priv);
	if (c) {
		c->pthread_id = arg->pthread_id;
		ret = 0;
	}
	spin_unlock_irqrestore(&vtask_lock, fl);
	return ret;
}

/* pthread_id 0: drv_task_id -> pthread_id; otherwise pthread_id -> drv_task_id */
int vos_utask_convert_hdl(VOS_TASK_IOARG *arg)
{
	unsigned long fl;
	int id, ret = -EINVAL;

	spin_lock_irqsave(&vtask_lock, fl);
	if (!arg->pthread_id) {
		struct vos_task_cell *c = utask_cell(arg->drv_task_id);

		if (c && c->pthread_id) {
			arg->pthread_id = c->pthread_id;
			ret = 0;
		}
	} else {
		for (id = 1; task_tbl && id < task_max; id++) {
			if (utask_mine(id, arg->pthread_id)) {
				arg->drv_task_id = id;
				ret = 0;
				break;
			}
		}
	}
	spin_unlock_irqrestore(&vtask_lock, fl);
	return ret;
}

/* one setter at a time: the priority recorded is the one the thread has */
static DEFINE_MUTEX(utask_prio_lock);

int vos_utask_set_priority(VOS_TASK_IOARG_PRIORITY *arg)
{
	struct vos_task_cell *c;
	bool priv = utask_priv();
	unsigned long fl;
	pid_t pid = 0;
	int ret = -EINVAL;

	mutex_lock(&utask_prio_lock);
	spin_lock_irqsave(&vtask_lock, fl);
	c = utask_cell_owned(arg->drv_task_id, priv);
	if (c) {
		pid = c->pid;
		ret = 0;
	}
	spin_unlock_irqrestore(&vtask_lock, fl);
	if (!ret)
		ret = utask_apply_prio(pid, arg->vos_prio, priv);
	if (!ret) {
		/* the id may have gone to another registration meanwhile */
		spin_lock_irqsave(&vtask_lock, fl);
		c = utask_cell_owned(arg->drv_task_id, priv);
		if (c && c->pid == pid)
			c->prio = arg->vos_prio;
		spin_unlock_irqrestore(&vtask_lock, fl);
	}
	mutex_unlock(&utask_prio_lock);
	return ret;
}

int vos_task_init(unsigned int max)
{
	task_tbl = vzalloc(array_size(max, sizeof(*task_tbl)));
	if (!task_tbl)
		return -ENOMEM;
	task_max = max;
	return 0;
}

void vos_task_exit(void)
{
	int id;

	/* tasks nobody destroyed: keep the threads, drop our references */
	for (id = 1; task_tbl && id < task_max; id++)
		if (task_tbl[id].used && !task_tbl[id].user && task_tbl[id].task)
			put_task_struct(task_tbl[id].task);
	vfree(task_tbl);
	task_tbl = NULL;
	task_max = 0;
}

/* ---- delays -------------------------------------------------------------- */

int vos_util_msec_to_tick(int msec)
{
	if (msec == -1)
		return -1;
	if (msec < 0) {
		vos_warn(rtos_util_debug_level, "negative msec %d, waiting forever\n", msec);
		return -1;
	}
	return msecs_to_jiffies(msec);
}
EXPORT_SYMBOL(vos_util_msec_to_tick);

void vos_util_delay_ms(int ms)
{
	if (ms < 0) {
		vos_warn(rtos_util_debug_level, "infinite delay not supported\n");
		return;
	}
	msleep(ms);
}
EXPORT_SYMBOL(vos_util_delay_ms);

void vos_util_delay_us(int us)
{
	if (us < 0) {
		vos_warn(rtos_util_debug_level, "negative delay %d\n", us);
		return;
	}
	usleep_range(us, us + 1);
}
EXPORT_SYMBOL(vos_util_delay_us);

void vos_util_delay_us_polling(int us)
{
	if (us < 0) {
		vos_warn(rtos_util_debug_level, "negative delay %d\n", us);
		return;
	}
	/* udelay() is only accurate for short delays: go in 1 ms steps */
	while (us > 1000) {
		udelay(1000);
		us -= 1000;
	}
	udelay(us);
}
EXPORT_SYMBOL(vos_util_delay_us_polling);
