/* SPDX-License-Identifier: GPL-2.0 */
/* Shared between the kwrap source files; not part of the exported API. */
#ifndef KWRAP_INTERNAL_H
#define KWRAP_INTERNAL_H

#include <linux/types.h>
#include <linux/printk.h>
#include <kwrap/nvt_type.h>
#include <kwrap/vos_ioctl.h>

#define KWRAP_NAME	"nvt_vos"

/*
 * debug levels (module parameters, vendor names): 0 off, 1 errors,
 * 2 warnings (default), 3+ more, 5 trace
 */
extern int rtos_dev_debug_level;
extern int rtos_cpu_debug_level;
extern int rtos_file_debug_level;
extern int rtos_flag_debug_level;
extern int rtos_mem_debug_level;
extern int rtos_perf_debug_level;
extern int rtos_task_debug_level;
extern int rtos_tasklet_debug_level;
extern int rtos_sem_debug_level;
extern int rtos_spinlock_debug_level;
extern int rtos_util_debug_level;
extern int vos_ioctl_debug_level;

#define vos_err(lvl, fmt, ...) do { \
	if ((lvl) >= 1) \
		pr_err("%s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define vos_warn(lvl, fmt, ...) do { \
	if ((lvl) >= 2) \
		pr_warn("%s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define vos_trace(lvl, fmt, ...) do { \
	if ((lvl) >= 5) \
		pr_info("%s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

typedef int (*vos_dump_fn)(const char *fmt, ...);

int vos_flag_init(unsigned int max);
void vos_flag_exit(void);
ER vos_flag_wait_common(PFLGPTN p_flgptn, ID flgid, FLGPTN waiptn, UINT wfmode,
			int timeout_tick, bool interruptible);

int vos_sem_init(unsigned int max);
void vos_sem_exit(void);
int vos_sem_wait_common(ID semid, int timeout_tick, bool interruptible);

int vos_task_init(unsigned int max);
void vos_task_exit(void);
/* user-space task bookkeeping for /dev/nvt_vos */
int vos_utask_set_uinfo(VOS_TASK_IOARG_UINFO *arg);
int vos_utask_get_uinfo(VOS_TASK_IOARG_UINFO *arg);
int vos_utask_reg_n_run(VOS_TASK_IOARG_REG_N_RUN *arg);
int vos_utask_destroy(VOS_TASK_IOARG *arg);
int vos_utask_return(VOS_TASK_IOARG *arg);
int vos_utask_resume(VOS_TASK_IOARG *arg);
int vos_utask_convert_hdl(VOS_TASK_IOARG *arg);
int vos_utask_set_priority(VOS_TASK_IOARG_PRIORITY *arg);
void vos_task_dump_table(vos_dump_fn dump);

void vos_perf_init(void);
void vos_perf_exit(void);

int vos_ioctl_init(void);
void vos_ioctl_exit(void);

int vos_proc_init(void);
void vos_proc_exit(void);

#endif /* KWRAP_INTERNAL_H */
