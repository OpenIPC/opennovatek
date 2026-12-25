/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_log: vg_semaphore_t (HDAL SDK vg_semaphore.h layout).
 *
 * vg_semaphore_*: a mutex that a task may take again; up to
 * max_thread_count (<= 20) tasks may be queued on it at once.
 * vg_sema_* / vg_down_timeout: the plain binary semaphore inside.
 */
#ifndef _COMM_UTIL_VG_SEMAPHORE_H_
#define _COMM_UTIL_VG_SEMAPHORE_H_

#include <kwrap/semaphore.h>
#include <kwrap/spinlock.h>

#define MAX_CONCURRENT_THREAD_COUNT	20
#define MAX_SEM_NAME_LEN		31

typedef struct {
	struct {
		void *task;
		int down_count;
	} thread_info[MAX_CONCURRENT_THREAD_COUNT];
	int max_thread_count;
	vk_spinlock_t spin_lock;
	struct vk_semaphore sem;
	char name[MAX_SEM_NAME_LEN + 1];
} vg_semaphore_t;

/* recursive semaphore; 0 */
int vg_semaphore_init(vg_semaphore_t *p_sem, int max_thread_count, char *name);
void vg_semaphore_exit(vg_semaphore_t *p_sem);
void vg_semaphore_down(vg_semaphore_t *p_sem);
void vg_semaphore_up(vg_semaphore_t *p_sem);

/* binary semaphore, initially free */
void vg_sema_init(vg_semaphore_t *p_sem);
void vg_sema_down(vg_semaphore_t *p_sem);
void vg_sema_up(vg_semaphore_t *p_sem);
/* 0, or nonzero (-ETIME) on timeout */
int vg_down_timeout(vg_semaphore_t *p_sem, unsigned int ms_timeout);

#endif /* _COMM_UTIL_VG_SEMAPHORE_H_ */
