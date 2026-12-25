// SPDX-License-Identifier: GPL-2.0
/*
 * vg_* helpers of open_log: recursive spinlock and semaphore, a timer
 * that runs its function in a kernel thread, an hrtimer wrapper, DMA
 * copy/fill on physical memory and DDR id lookups.
 */
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/soc/nvt/nvtmem.h>
#include <kwrap/util.h>
#include <comm/log.h>
#include <comm/nvt_dmasys.h>
#include <comm/util/vg_lock.h>
#include <comm/util/vg_memcpy.h>
#include <comm/util/vg_semaphore.h>
#include <comm/util/vg_timer.h>
#include "log_logic.h"

#define VG_TIMER_MAGIC		0x17117717
#define VG_TIMER_MAX_DELAY_MS	10000

/* vg_spinlock_t */

void __vg_raw_lock_init(vg_spinlock_t *l, int type, const char *func)
{
	l->task = NULL;
	l->lock_cnt = 0;
	l->magic = VG_LOCK_ST_MAGIC;
	l->flags = 0;
	if (type <= __TYPE_SPINLOCK_IRQSAVE)
		vk_spin_lock_init(&l->lock);
}
EXPORT_SYMBOL(__vg_raw_lock_init);

void __vg_raw_lock(vg_spinlock_t *l, unsigned long *flags, int type, const char *func)
{
	if (l->magic != VG_LOCK_ST_MAGIC)
		panic("Invalid vg_spin_lock (%s)\n", func);
	if (l->task != current) {
		switch (type) {
		case __TYPE_SPINLOCK_IRQ:
			vk_spin_lock_irq(&l->lock);
			break;
		case __TYPE_SPINLOCK_IRQSAVE:
			*flags = _vk_raw_spin_lock_irqsave(&l->lock);
			break;
		default:
			vk_spin_lock(&l->lock);
			break;
		}
		l->task = current;
		l->flags = type;
	}
	l->lock_cnt++;
}
EXPORT_SYMBOL(__vg_raw_lock);

void __vg_raw_unlock(vg_spinlock_t *l, unsigned long *flags, int type, const char *func)
{
	if (l->magic != VG_LOCK_ST_MAGIC)
		panic("Invalid vg_spin_lock (%s)\n", func);
	if (l->task != current || !l->lock_cnt)
		panic("Error: vg_spin_unlock of a lock not held (%s)\n", func);
	if (--l->lock_cnt)
		return;
	l->task = NULL;
	if (type == __TYPE_SPINLOCK_IRQSAVE)
		vk_spin_unlock_irqrestore(&l->lock, *flags);
	else if (l->flags == __TYPE_SPINLOCK_IRQ)
		/* taken with vg_spin_lock_irq(), released with vg_spin_unlock() */
		vk_spin_unlock_irq(&l->lock);
	else
		vk_spin_unlock(&l->lock);
}
EXPORT_SYMBOL(__vg_raw_unlock);

/* vg_semaphore_t */

int vg_semaphore_init(vg_semaphore_t *s, int max_thread_count, char *name)
{
	if (max_thread_count > MAX_CONCURRENT_THREAD_COUNT) {
		printm("VG", "Exceed max thread count. setting(%d) max(%d)\n",
		       max_thread_count, MAX_CONCURRENT_THREAD_COUNT);
		pr_err("Exceed max thread count. setting(%d) max(%d)\n",
		       max_thread_count, MAX_CONCURRENT_THREAD_COUNT);
		return 0;
	}
	memset(s->thread_info, 0, sizeof(s->thread_info));
	s->max_thread_count = max_thread_count;
	vk_sema_init(&s->sem, 1);
	vk_spin_lock_init(&s->spin_lock);
	strscpy(s->name, name ? name : "", sizeof(s->name));
	printm("VG", "##sem(%s) init\n", s->name);
	return 0;
}
EXPORT_SYMBOL(vg_semaphore_init);

void vg_semaphore_exit(vg_semaphore_t *s)
{
	int i;

	if (!s)
		return;
	for (i = 0; i < s->max_thread_count; i++) {
		if (s->thread_info[i].task && s->thread_info[i].down_count) {
			printm("VG", "Error! semaphore(%s) is still using before being destroyed.\n",
			       s->name);
			pr_err("Error! semaphore(%s) is still using before being destroyed.\n",
			       s->name);
		}
	}
	printm("VG", "##sem(%s) exit\n", s->name);
}
EXPORT_SYMBOL(vg_semaphore_exit);

/* the slot of current, or a free one; -1 if the table is full */
static int vg_sem_slot(vg_semaphore_t *s)
{
	int i, free = -1;

	for (i = 0; i < s->max_thread_count; i++) {
		if (s->thread_info[i].task == current)
			return i;
		if (!s->thread_info[i].task && free < 0)
			free = i;
	}
	return free;
}

static void vg_sem_full(void)
{
	printm("VG", "Error! Too many threads would like to call down/up in the same function with reentry flow.\n");
	pr_err("Error! Too many threads would like to call down/up in the same function with reentry flow.\n");
	damnit("VG");
}

void vg_semaphore_down(vg_semaphore_t *s)
{
	unsigned long flags;
	bool first;
	int i;

	flags = _vk_raw_spin_lock_irqsave(&s->spin_lock);
	i = vg_sem_slot(s);
	if (i < 0) {
		vk_spin_unlock_irqrestore(&s->spin_lock, flags);
		vg_sem_full();
		return;
	}
	first = !s->thread_info[i].task;
	s->thread_info[i].task = current;
	s->thread_info[i].down_count++;
	vk_spin_unlock_irqrestore(&s->spin_lock, flags);
	if (first)
		vk_down(&s->sem);
}
EXPORT_SYMBOL(vg_semaphore_down);

void vg_semaphore_up(vg_semaphore_t *s)
{
	unsigned long flags;
	bool last = false;
	int i;

	flags = _vk_raw_spin_lock_irqsave(&s->spin_lock);
	for (i = 0; i < s->max_thread_count; i++)
		if (s->thread_info[i].task == current)
			break;
	if (i == s->max_thread_count || !s->thread_info[i].down_count) {
		vk_spin_unlock_irqrestore(&s->spin_lock, flags);
		pr_err("%s %d:assert error!\n", __func__, __LINE__);
		damnit("VG");
		return;
	}
	if (--s->thread_info[i].down_count == 0) {
		s->thread_info[i].task = NULL;
		last = true;
	}
	vk_spin_unlock_irqrestore(&s->spin_lock, flags);
	if (last)
		vk_up(&s->sem);
}
EXPORT_SYMBOL(vg_semaphore_up);

void vg_sema_init(vg_semaphore_t *s)
{
	vk_sema_init(&s->sem, 1);
}
EXPORT_SYMBOL(vg_sema_init);

void vg_sema_down(vg_semaphore_t *s)
{
	vk_down(&s->sem);
}
EXPORT_SYMBOL(vg_sema_down);

void vg_sema_up(vg_semaphore_t *s)
{
	vk_up(&s->sem);
}
EXPORT_SYMBOL(vg_sema_up);

int vg_down_timeout(vg_semaphore_t *s, unsigned int ms_timeout)
{
	return vk_down_timeout(&s->sem, msecs_to_jiffies(ms_timeout));
}
EXPORT_SYMBOL(vg_down_timeout);

/* vg_timer_t */

static void vg_timer_invalid(void *t)
{
	printm("VG", "Invalid vg_timer(0x%p)\n", t);
	pr_err("Invalid vg_timer(0x%p)\n", t);
	damnit("VG");
}

static void vg_timer_kick(vg_timer_t *t)
{
	unsigned long flags = _vk_raw_spin_lock_irqsave(&t->thread_lock);

	if (t->is_thread_job != 2)
		t->is_thread_job = 1;
	wake_up(&t->wait_queue);
	vk_spin_unlock_irqrestore(&t->thread_lock, flags);
}

static void vg_timer_expired(struct timer_list *tl)
{
	vg_timer_kick(from_timer((vg_timer_t *)NULL, tl, timer));
}

/*
 * The timer thread. vg_timer_exit() from another task stops it with
 * kthread_stop(); called from the timer function it sets
 * free_when_thread_end and the thread ends by itself once the function
 * returns (as in the vendor module, t is read once more after func).
 */
static int vg_timer_thread(void *arg)
{
	vg_timer_t *t = arg;

	set_user_nice(current, t->nice);
	t->p_destroy_task = current;
	while (!kthread_should_stop()) {
		void (*func)(void *) = NULL;
		unsigned long flags;
		void *data = NULL;

		wait_event_interruptible_timeout(t->wait_queue,
			READ_ONCE(t->is_thread_job) == 1 || kthread_should_stop(), HZ);
		flags = _vk_raw_spin_lock_irqsave(&t->thread_lock);
		if (t->is_thread_job == 1) {
			t->is_thread_job = 0;
			func = t->func;
			data = t->data;
		}
		vk_spin_unlock_irqrestore(&t->thread_lock, flags);
		if (func)
			func(data);
		if (READ_ONCE(t->free_when_thread_end)) {
			/* nobody calls kthread_stop(): drop vg_timer_init()'s reference */
			put_task_struct(current);
			return 0;
		}
	}
	return 0;
}

int vg_timer_init(vg_timer_t *t, char *name)
{
	struct task_struct *task;

	if (!t)
		return -1;
	memset(t, 0, sizeof(*t));
	t->st_magic = VG_TIMER_MAGIC;
	vk_spin_lock_init(&t->thread_lock);
	init_waitqueue_head(&t->wait_queue);
	timer_setup(&t->timer, vg_timer_expired, 0);
	strscpy(t->name, name ? name : "", sizeof(t->name));
	task = kthread_create(vg_timer_thread, t, "gm_%s", t->name);
	if (IS_ERR(task)) {
		printm("VG", "Create timer thread failed. name(%s)\n", t->name);
		pr_err("Create timer thread failed. name(%s)\n", t->name);
		damnit("VG");
		t->st_magic = 0;
		return -1;
	}
	get_task_struct(task);	/* the thread may end on its own (exit from func) */
	t->task = task;
	wake_up_process(task);
	return 0;
}
EXPORT_SYMBOL(vg_timer_init);

int vg_timer_start(vg_timer_t *t, unsigned long delay_ms, void (*func)(void *data), void *data)
{
	unsigned long flags;

	if (t->st_magic != VG_TIMER_MAGIC) {
		vg_timer_invalid(t);
		return -1;
	}
	if (delay_ms > VG_TIMER_MAX_DELAY_MS) {
		printm("VG", "Probably Error! Timer delay(%lums) very large?\n", delay_ms);
		pr_err("Probably Error! Timer delay(%lums) very large?\n", delay_ms);
		damnit("VG");
		return -1;
	}
	if (!func)
		return -1;
	flags = _vk_raw_spin_lock_irqsave(&t->thread_lock);
	t->func = func;
	t->data = data;
	vk_spin_unlock_irqrestore(&t->thread_lock, flags);
	if (!delay_ms)
		vg_timer_kick(t);
	else if (!timer_pending(&t->timer))
		mod_timer(&t->timer, jiffies + msecs_to_jiffies(delay_ms));
	return 0;
}
EXPORT_SYMBOL(vg_timer_start);

int vg_timer_cancel(vg_timer_t *t)
{
	if (t->st_magic != VG_TIMER_MAGIC) {
		vg_timer_invalid(t);
		return 0;
	}
	return del_timer_sync(&t->timer);
}
EXPORT_SYMBOL(vg_timer_cancel);

void vg_timer_set_nice(vg_timer_t *t, int nice)
{
	if (t->st_magic != VG_TIMER_MAGIC) {
		vg_timer_invalid(t);
		return;
	}
	t->nice = nice;
	if (t->task)
		set_user_nice(t->task, nice);
}
EXPORT_SYMBOL(vg_timer_set_nice);

int vg_timer_exit(vg_timer_t *t)
{
	struct task_struct *task = t->task;
	unsigned long flags;

	if (t->st_magic != VG_TIMER_MAGIC) {
		vg_timer_invalid(t);
		return 0;
	}
	flags = _vk_raw_spin_lock_irqsave(&t->thread_lock);
	t->is_thread_job = 2;
	wake_up(&t->wait_queue);
	vk_spin_unlock_irqrestore(&t->thread_lock, flags);
	del_timer_sync(&t->timer);
	t->st_magic = 0;
	if (task == current) {
		/* from the timer function: the thread ends after it returns */
		t->free_when_thread_end = 1;
		return 0;
	}
	kthread_stop(task);
	put_task_struct(task);
	return 0;
}
EXPORT_SYMBOL(vg_timer_exit);

/* vg_hrtimer_t */

void vg_hrtimer_init(vg_hrtimer_t *t)
{
	t->st_magic = VG_TIMER_MAGIC;
	hrtimer_init(&t->sim_ref_clk, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
}
EXPORT_SYMBOL(vg_hrtimer_init);

int vg_hrtimer_start(vg_hrtimer_t *t, enum hrtimer_restart (*handler)(struct hrtimer *timer),
		     unsigned long delay_ms)
{
	if (t->st_magic != VG_TIMER_MAGIC) {
		printm("VG", "Invalid vg_hrtimer(0x%p)\n", t);
		pr_err("Invalid vg_hrtimer(0x%p)\n", t);
		damnit("VG");
		return 0;
	}
	if (!handler) {
		pr_err("vg_hrtimer_start:check hrtimer callback fail\n");
		return 0;
	}
	t->sim_ref_clk.function = handler;
	hrtimer_start(&t->sim_ref_clk, ms_to_ktime(delay_ms), HRTIMER_MODE_REL);
	return 1;
}
EXPORT_SYMBOL(vg_hrtimer_start);

int vg_hrtimer_cancel(vg_hrtimer_t *t)
{
	int r = hrtimer_cancel(&t->sim_ref_clk);

	t->st_magic = 0;
	return r;
}
EXPORT_SYMBOL(vg_hrtimer_cancel);

/* DMA helpers and DDR ids */

int vg_memcpy(int dst_ddr_id, unsigned int dst_pa, int src_ddr_id, unsigned int src_pa, int size)
{
	int r;

	if (size & 3) {
		pr_err("vg_memcpy: size(%d) is not 4 alignment\n", size);
		return -1;
	}
	r = nvtmem_dma_memcpy(dst_ddr_id, dst_pa, src_ddr_id, src_pa, size);
	if (r) {
		pr_err("vg_memcpy: dma from ddr%d %#x to ddr%d %#x with size = %d fail:%d!\n",
		       src_ddr_id, src_pa, dst_ddr_id, dst_pa, size, r);
		return -1;
	}
	return 0;
}
EXPORT_SYMBOL(vg_memcpy);

void vg_memset(int ddr_id, unsigned int addr_pa, unsigned int pattern, int size)
{
	int r;

	if (ddr_id > 0) {
		pr_err("vg_memset: Not support ddr%d\n", ddr_id);
		return;
	}
	r = nvtmem_dma_memset(ddr_id, addr_pa, size, pattern);
	if (r)
		pr_err("vg_memset: dma ddr%d addr %#x with size = %d fail:%d!\n",
		       ddr_id, addr_pa, size, r);
}
EXPORT_SYMBOL(vg_memset);

int vg_ddr_to_chip(int ddr_id)
{
	nvtmem_ddrinfo_t info;
	int i;

	nvtmem_get_ddrinfo(&info);
	for (i = 0; i < info.nr_banks && i < MAX_DDR_NR; i++)
		if ((int)info.bank[i].ddrid == ddr_id)
			return info.bank[i].chip;
	pr_err("[FD] vg_ddr_to_chip fail, ddr_id %d\n", ddr_id);
	return -1;
}
EXPORT_SYMBOL(vg_ddr_to_chip);

int pa2ddrid(unsigned int pa)
{
	nvtmem_ddrinfo_t info;
	int i;

	nvtmem_get_ddrinfo(&info);
	for (i = 0; i < info.nr_banks && i < MAX_DDR_NR; i++) {
		const struct membank_s *b = &info.bank[i];

		if (b->chip == 0 && log_pa_in_bank(b->start, b->size, pa))
			return b->ddrid;
	}
	pr_err("[pa2ddrid] can not get ddrid from physical address !!!\n");
	for (i = 0; i < info.nr_banks && i < MAX_DDR_NR; i++)
		pr_err("[pa2ddrid] check pa:0x%x  i:%d  ddr start addr:%lx ddr size:%lx chip:%d\n",
		       pa, i, (unsigned long)info.bank[i].start, info.bank[i].size,
		       info.bank[i].chip);
	pr_err("[pa2ddrid] try cat /proc/nvtmem/dram_map to get more information\n");
	pr_err("[pa2ddrid] please check the hdal-memory parameters in the nvt-mem-tbl.dtsi file\n");
	return -1;
}
EXPORT_SYMBOL(pa2ddrid);
