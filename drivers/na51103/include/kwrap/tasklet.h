/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VOS tasklets. struct vos_tasklet_struct has the layout of the kernel's
 * struct tasklet_struct (Linux 5.10) and is handed to it directly.
 */
#ifndef _VOS_TASKLET_H_
#define _VOS_TASKLET_H_

#include <kwrap/nvt_type.h>

typedef struct {
	int counter;
} vos_atomic_t;

struct vos_tasklet_struct {
	struct vos_tasklet_struct *next;
	unsigned long state;
	vos_atomic_t count;
	unsigned char usecallback;	/* kernel's bool use_callback */
	void (*func)(unsigned long);
	unsigned long data;
};

void vos_tasklet_init(struct vos_tasklet_struct *t, void (*func)(unsigned long), unsigned long data);
void vos_tasklet_hi_schedule(struct vos_tasklet_struct *t);
void vos_tasklet_schedule(struct vos_tasklet_struct *t);
void vos_tasklet_kill(struct vos_tasklet_struct *t);

#endif /* _VOS_TASKLET_H_ */
