/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_log: vg_timer_t, a one-shot timer whose function runs in its own
 * kernel thread ("gm_<name>"), and vg_hrtimer_t (HDAL SDK vg_timer.h
 * layout).
 */
#ifndef _COMM_UTIL_VG_TIMER_H_
#define _COMM_UTIL_VG_TIMER_H_

#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/timer.h>
#include <linux/wait.h>
#include <kwrap/spinlock.h>

#define MAX_TIMER_NAME_LEN	31

typedef struct vg_timer_tag {
	void (*func)(void *);
	void *data;

	struct task_struct *task;
	struct timer_list timer;
	int nice;
	unsigned int st_magic;
	int is_thread_job;	/* 0 idle, 1 run func once, 2 thread exiting */
	vk_spinlock_t thread_lock;
	char name[MAX_TIMER_NAME_LEN + 1];
	struct task_struct *p_destroy_task;	/* the timer thread itself */
	int free_when_thread_end;		/* vg_timer_exit() from func */
	wait_queue_head_t wait_queue;
} vg_timer_t;

typedef struct vg_hrtimer_tag {
	unsigned int st_magic;
	struct hrtimer sim_ref_clk;
} vg_hrtimer_t;

/* 0, or -1 (NULL timer, thread creation failed) */
int vg_timer_init(vg_timer_t *vg_timer, char *name);
/* stops the thread; may be called from the timer function itself */
int vg_timer_exit(vg_timer_t *vg_timer);
/*
 * Run func(data) in the timer thread after delay_ms (<= 10000; 0: now).
 * If the timer is already pending it keeps its expiry but takes the new
 * func/data. 0, or -1.
 */
int vg_timer_start(vg_timer_t *vg_timer, unsigned long delay_ms,
		   void (*func)(void *data), void *data);
/* del_timer_sync(): 1 if a pending expiry was cancelled */
int vg_timer_cancel(vg_timer_t *vg_timer);
/* nice value of the timer thread */
void vg_timer_set_nice(vg_timer_t *vg_timer, int nice);

/* CLOCK_MONOTONIC, relative */
void vg_hrtimer_init(vg_hrtimer_t *sim_clk_timer);
/* 1, or 0 for an uninitialised timer or no handler */
int vg_hrtimer_start(vg_hrtimer_t *sim_clk_timer,
		     enum hrtimer_restart (*handler)(struct hrtimer *timer),
		     unsigned long delay_ms);
int vg_hrtimer_cancel(vg_hrtimer_t *sim_clk_timer);

#endif /* _COMM_UTIL_VG_TIMER_H_ */
