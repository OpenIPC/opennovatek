/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VOS tasks: kernel threads with a VOS priority.
 *
 * VOS priority 1 is the highest, 30 the lowest; 0 means "leave the kernel
 * default" (SCHED_NORMAL). 1..30 map to SCHED_RR priority 99 - prio.
 *
 * Usage in a driver:
 *
 *	static THREAD_DECLARE(my_thread, arg)
 *	{
 *		THREAD_ENTRY();
 *		while (!THREAD_SHOULD_STOP) { ... }
 *		THREAD_RETURN(0);
 *	}
 *	THREAD_CREATE(h, my_thread, ctx, "my_thread");
 *	THREAD_RESUME(h);
 *	...
 *	THREAD_DESTROY(h);	(kthread_stop + release)
 */
#ifndef _VOS_TASK_H_
#define _VOS_TASK_H_

#include <kwrap/nvt_type.h>

#define VOS_RES_TYPE_INVALID	0
#define VOS_RES_TYPE_FLAG	1
#define VOS_RES_TYPE_SEM	2

#define VOS_DEF_STACK_SIZE	(8 * 1024)

#define VK_TASK_HIGHEST_PRIORITY	1
#define VK_TASK_LOWEST_PRIORITY		30

#if defined(__KERNEL__)
#include <linux/kthread.h>
#include <linux/sched.h>
#include <linux/kernel.h>
typedef struct task_struct *VK_TASK_HANDLE;
#else
typedef unsigned long int VK_TASK_HANDLE;
#endif

/* fp is "int fn(void *parm)"; the thread starts stopped, see vos_task_resume(). */
VK_TASK_HANDLE vos_task_create(void *fp, void *parm, const char name[], int priority, int stksize);
void vos_task_destroy(VK_TASK_HANDLE task_hdl);
void vos_task_enter(void);
int vos_task_return(int rtn_val);
void vos_task_dump(int (*dump)(const char *fmt, ...));
void vos_task_dump_by_tskhdl(int (*dump)(const char *fmt, ...), VK_TASK_HANDLE task_hdl);
BOOL vos_task_chk_hdl_valid(VK_TASK_HANDLE task_hdl);
int vos_task_get_tid(void);
void vos_task_set_priority(VK_TASK_HANDLE task_hdl, int priority);
VK_TASK_HANDLE vos_task_get_handle(void);
int vos_task_resume(VK_TASK_HANDLE task_hdl);
int vos_task_get_name(VK_TASK_HANDLE task_hdl, char *name, unsigned int len);

/* obsolete, use vos_util_delay_ms() */
void vos_task_delay_ms(int ms);
/* kthread_should_stop() for a vos task (exported by the AArch64 vendor build) */
int vos_task_should_stop(void);
/* table size and cells in use (exported by the AArch64 vendor build) */
int vos_task_max_cnt(void);
int vos_task_used_cnt(void);

#if defined(__KERNEL__)
#define THREAD_HANDLE				VK_TASK_HANDLE
#define THREAD_RETTYPE				int
#define THREAD_DECLARE(name, arglist)		THREAD_RETTYPE name(void *arglist)
#define THREAD_CREATE(handle, fp, parm, name)	handle = vos_task_create(fp, (void *)(parm), name, 0, VOS_DEF_STACK_SIZE)
#define THREAD_RESUME(handle)			vos_task_resume(handle)
#define THREAD_ENTRY()				vos_task_enter()
#define THREAD_SHOULD_STOP			kthread_should_stop()
#define THREAD_DESTROY(handle)			vos_task_destroy(handle)
#define THREAD_RETURN(value)			return vos_task_return(value)
#define THREAD_SELF(handle)			handle = vos_task_get_handle()
#define THREAD_TID(thread_tid)			thread_tid = vos_task_get_tid()
#define THREAD_SET_PRIORITY(handle, pri)	vos_task_set_priority(handle, pri)
#endif

#endif /* _VOS_TASK_H_ */
