/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VOS counting semaphores (ID based, shared with user space through
 * /dev/nvt_vos) and vk_semaphore, a Linux semaphore in a fixed-size
 * container that can be defined statically without an initialiser call.
 */
#ifndef _VOS_SEMAPHORE_H_
#define _VOS_SEMAPHORE_H_

#include <kwrap/nvt_type.h>

/* 0 on success, -1 on failure */
int vos_sem_create(ID *p_semid, int init_cnt, char *name);
void vos_sem_destroy(ID semid);
/* uninterruptible, no timeout: 0, or -1 for a bad id */
int vos_sem_wait(ID semid);
/* uninterruptible; timeout_tick in jiffies, -1 forever: 0, E_TMOUT, -1 */
int vos_sem_wait_timeout(ID semid, int timeout_tick);
/* 0, E_RLWAI on a signal, -1 */
int vos_sem_wait_interruptible(ID semid);
void vos_sem_sig(ID semid);
char *vos_sem_get_name(ID semid);
void vos_sem_dump(int (*dump)(const char *fmt, ...), int level);
/* table size and semaphores in use (not in the NA51089 vendor module) */
int vos_sem_max_cnt(void);
int vos_sem_used_cnt(void);

#define vos_sem_isig	vos_sem_sig

#define SEM_HANDLE				ID
#define SEM_SIGNAL(id)				vos_sem_sig(id)
#define SEM_SIGNAL_ISR(id)			vos_sem_isig(id)
#define SEM_WAIT(id)				vos_sem_wait(id)
#define SEM_WAIT_TIMEOUT(id, timeout)		vos_sem_wait_timeout(id, timeout)
#define SEM_WAIT_INTERRUPTIBLE(id)		vos_sem_wait_interruptible(id)
#define SEM_CREATE(id, init_cnt)		vos_sem_create(&id, init_cnt, (char *)#id)
#define OS_CONFIG_SEMPHORE(id, attr, cnt, max_cnt)	vos_sem_create(&id, max_cnt, (char *)#id)
#define SEM_DESTROY(id)				vos_sem_destroy(id)

#if defined(__KERNEL__)
/*
 * 64 bytes, as in the vendor build (kwrap 1.00.003). A zero init_tag means
 * "not set up yet"; the first operation initialises the embedded semaphore
 * with .count.
 */
struct vk_semaphore {
	unsigned int init_tag;
	unsigned int count;
	unsigned int buf[14];
};
#define VK_SEMAPHORE_SIZE	64

#define __VK_SEMAPHORE_INITIALIZER(name, n)	{ .init_tag = 0, .count = (n), .buf = { 0 } }
#define VK_DEFINE_SEMAPHORE(name) \
	struct vk_semaphore name = __VK_SEMAPHORE_INITIALIZER(name, 1)

void vk_sema_init(struct vk_semaphore *p_vksem, int val);
void vk_down(struct vk_semaphore *p_vksem);
int vk_down_interruptible(struct vk_semaphore *p_vksem);
int vk_down_killable(struct vk_semaphore *p_vksem);
int vk_down_trylock(struct vk_semaphore *p_vksem);
int vk_down_timeout(struct vk_semaphore *p_vksem, long jiffies);
void vk_up(struct vk_semaphore *p_vksem);
#endif

#endif /* _VOS_SEMAPHORE_H_ */
