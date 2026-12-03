// SPDX-License-Identifier: GPL-2.0
/*
 * open_kwrap: VOS kernel wrapper for the NA51103 HDAL modules.
 *
 * Module parameters keep the vendor names: the table sizes and one debug
 * level per area.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include "kwrap_internal.h"

static unsigned int max_flag_count = 300;
static unsigned int max_task_count = 100;
static unsigned int max_sem_count = 999;
module_param(max_flag_count, uint, 0444);
MODULE_PARM_DESC(max_flag_count, "Set Max flag count");
module_param(max_task_count, uint, 0444);
MODULE_PARM_DESC(max_task_count, "Set Max task count");
module_param(max_sem_count, uint, 0444);
MODULE_PARM_DESC(max_sem_count, "Set Max sem count");

#define VOS_DEBUG_PARAM(name) \
	int name = 2; \
	module_param(name, int, 0644); \
	MODULE_PARM_DESC(name, "Debug message level")

VOS_DEBUG_PARAM(rtos_dev_debug_level);
VOS_DEBUG_PARAM(rtos_cpu_debug_level);
VOS_DEBUG_PARAM(rtos_file_debug_level);
VOS_DEBUG_PARAM(rtos_flag_debug_level);
VOS_DEBUG_PARAM(rtos_mem_debug_level);
VOS_DEBUG_PARAM(rtos_perf_debug_level);
VOS_DEBUG_PARAM(rtos_task_debug_level);
VOS_DEBUG_PARAM(rtos_tasklet_debug_level);
VOS_DEBUG_PARAM(rtos_sem_debug_level);
VOS_DEBUG_PARAM(rtos_spinlock_debug_level);
VOS_DEBUG_PARAM(rtos_util_debug_level);
VOS_DEBUG_PARAM(vos_ioctl_debug_level);

static int __init kwrap_init(void)
{
	int ret;

	if (max_flag_count < 2 || max_flag_count > 1000 ||
	    max_task_count < 2 || max_task_count > 500 ||
	    max_sem_count < 2 || max_sem_count > 2000) {
		pr_err("nvt_vos: table sizes flag %u (2..1000) task %u (2..500) sem %u (2..2000)\n",
		       max_flag_count, max_task_count, max_sem_count);
		return -EINVAL;
	}

	ret = vos_flag_init(max_flag_count);
	if (ret)
		return ret;
	ret = vos_sem_init(max_sem_count);
	if (ret)
		goto err_flag;
	ret = vos_task_init(max_task_count);
	if (ret)
		goto err_sem;
	vos_perf_init();
	ret = vos_ioctl_init();
	if (ret)
		goto err_task;
	ret = vos_proc_init();
	if (ret)
		goto err_ioctl;
	pr_info("nvt_vos: open kwrap, %u flags, %u semaphores, %u tasks\n",
		max_flag_count, max_sem_count, max_task_count);
	return 0;

err_ioctl:
	vos_ioctl_exit();
err_task:
	vos_perf_exit();
	vos_task_exit();
err_sem:
	vos_sem_exit();
err_flag:
	vos_flag_exit();
	return ret;
}

static void __exit kwrap_exit(void)
{
	vos_proc_exit();
	vos_ioctl_exit();
	vos_perf_exit();
	vos_task_exit();
	vos_sem_exit();
	vos_flag_exit();
}

module_init(kwrap_init);
module_exit(kwrap_exit);

MODULE_DESCRIPTION("VOS kernel wrapper (open replacement for kwrap.ko)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
