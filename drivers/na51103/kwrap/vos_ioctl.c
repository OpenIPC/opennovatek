// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/nvt_vos: VOS objects for the user-space HDAL libraries. The device
 * takes the first minor of the shared HDAL major (vos_alloc_chrdev_region).
 * The ABI is in include/kwrap/vos_ioctl.h.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/capability.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/reboot.h>
#include <linux/uaccess.h>
#include <kwrap/cpu.h>
#include <kwrap/dev.h>
#include <kwrap/error_no.h>
#include <kwrap/flag.h>
#include <kwrap/perf.h>
#include <kwrap/semaphore.h>
#include <kwrap/task.h>
#include <kwrap/util.h>
#include "kwrap_internal.h"

/* vendor kwrap 1.01.005 (AArch32) / 1.02.013 (AArch64) */
NVT_ABI_SIZE(VOS_FLAG_IOARG, 64, 80);
NVT_ABI_OFFSET(VOS_FLAG_IOARG, init_pattern, 12, 24);
NVT_ABI_OFFSET(VOS_FLAG_IOARG, name, 24, 40);
NVT_ABI_SIZE(VOS_SEM_IOARG, 48, 48);
NVT_ABI_SIZE(VOS_TASK_IOARG, 8, 16);
NVT_ABI_SIZE(VOS_TASK_IOARG_UINFO, 36, 48);
NVT_ABI_SIZE(VOS_TASK_IOARG_REG_N_RUN, 40, 56);
NVT_ABI_SIZE(VOS_PERF_IOARG, 28, 40);
NVT_ABI_SIZE(VOS_CPU_IOARG, 16, 24);
NVT_ABI_SIZE(VOS_CPU_IOARG_SYNC_CPU, 16, 24);
NVT_ABI_SIZE(VOS_CPU_IOARG_VA_PA, 8, 16);
NVT_ABI_SIZE(VOS_DEBUG_IOARG, 4, 8);
NVT_ABI_VALUE(VOS_FLAG_IOCMD_WAIT, 0xC0405603, 0xC0505603);
NVT_ABI_VALUE(VOS_SEM_IOCMD_WAIT, 0x4030560B, 0x4030560B);
NVT_ABI_VALUE(VOS_TASK_IOCMD_REG_N_RUN, 0x40285614, 0x40385614);
NVT_ABI_VALUE(VOS_TASK_IOCMD_SET_UINFO, 0x40245619, 0x40305619);
NVT_ABI_VALUE(VOS_PERF_IOCMD_LIST_RESET, 0x401C5621, 0x40285621);
NVT_ABI_VALUE(VOS_CPU_IOCMD_DCACHE_SYNC, 0x40105628, 0x40185628);
NVT_ABI_VALUE(VOS_DEBUG_IOCMD_HALT, 0x40045632, 0x40085632);
NVT_ABI_VALUE(VOS_FLAG_IOCMD_INFO, 0xC0085606, 0xC0085606);
NVT_ABI_VALUE(VOS_SEM_IOCMD_INFO, 0x4008560E, 0x4008560E);
NVT_ABI_VALUE(VOS_TASK_IOCMD_INFO, 0x4008561C, 0x4008561C);

static dev_t vos_devt;
static struct cdev vos_cdev;
static struct class *vos_class;
static struct device *vos_device;

/* interrupted waits restart or become EINTR in user space */
static long wait_result(int ret)
{
	return ret == E_RLWAI ? -ERESTARTSYS : ret;
}

/* VOS_{FLAG,SEM,TASK}_IOCMD_INFO: table size and objects in use */
static long ioc_info(void __user *uarg, int max_cnt, int used_cnt)
{
	VOS_FLAG_IOARG_INFO a = { .max_cnt = max_cnt, .used_cnt = used_cnt };

	return copy_to_user(uarg, &a, sizeof(a)) ? -EFAULT : 0;
}

static long ioc_flag(unsigned int cmd, void __user *uarg)
{
	VOS_FLAG_IOARG a;
	ID id;
	long ret;

	if (copy_from_user(&a, uarg, sizeof(a)))
		return -EFAULT;
	a.name[sizeof(a.name) - 1] = '\0';

	switch (cmd) {
	case VOS_FLAG_IOCMD_CREATE:
		ret = vos_flag_create(&id, &a.init_pattern, a.name);
		if (ret)
			return ret;
		a.id = id;
		break;
	case VOS_FLAG_IOCMD_SET:
		return vos_flag_set(a.id, a.bits);
	case VOS_FLAG_IOCMD_CLR:
		return vos_flag_clr(a.id, a.bits);
	case VOS_FLAG_IOCMD_WAIT: {
		FLGPTN seen = 0;

		ret = vos_flag_wait_common(&seen, a.id, a.bits, a.mode,
					   vos_util_msec_to_tick(a.timeout_tick), a.interruptible);
		if (ret == E_RLWAI)
			return wait_result(ret);
		a.bits = seen;
		if (copy_to_user(uarg, &a, sizeof(a)))
			return -EFAULT;
		return ret;
	}
	case VOS_FLAG_IOCMD_CHK:
		a.bits = vos_flag_chk(a.id, a.bits);
		break;
	case VOS_FLAG_IOCMD_DESTROY:
		return vos_flag_destroy(a.id);
	default:
		return -ENOTTY;
	}
	return copy_to_user(uarg, &a, sizeof(a)) ? -EFAULT : 0;
}

static long ioc_sem(unsigned int cmd, void __user *uarg)
{
	VOS_SEM_IOARG a;
	ID id;

	if (copy_from_user(&a, uarg, sizeof(a)))
		return -EFAULT;
	a.name[sizeof(a.name) - 1] = '\0';

	switch (cmd) {
	case VOS_SEM_IOCMD_CREATE:
		if (vos_sem_create(&id, a.init_cnt, a.name))
			return -ENOMEM;
		a.semid = id;
		return copy_to_user(uarg, &a, sizeof(a)) ? -EFAULT : 0;
	case VOS_SEM_IOCMD_WAIT:
		return wait_result(vos_sem_wait_common(a.semid, vos_util_msec_to_tick(a.timeout_tick),
						       a.interruptible));
	case VOS_SEM_IOCMD_SIG:
		vos_sem_sig(a.semid);
		return 0;
	case VOS_SEM_IOCMD_DESTROY:
		vos_sem_destroy(a.semid);
		return 0;
	}
	return -ENOTTY;
}

static long ioc_task(unsigned int cmd, void __user *uarg)
{
	union {
		VOS_TASK_IOARG t;
		VOS_TASK_IOARG_UINFO u;
		VOS_TASK_IOARG_REG_N_RUN r;
		VOS_TASK_IOARG_PRIORITY p;
	} a;
	size_t sz = _IOC_SIZE(cmd);
	bool out = true;
	int ret;

	if (sz > sizeof(a) || copy_from_user(&a, uarg, sz))
		return -EFAULT;

	switch (cmd) {
	case VOS_TASK_IOCMD_SET_UINFO:
		a.u.name[sizeof(a.u.name) - 1] = '\0';
		ret = vos_utask_set_uinfo(&a.u);
		break;
	case VOS_TASK_IOCMD_GET_UINFO:
		ret = vos_utask_get_uinfo(&a.u);
		break;
	case VOS_TASK_IOCMD_REG_N_RUN:
		ret = vos_utask_reg_n_run(&a.r);
		break;
	case VOS_TASK_IOCMD_DESTROY:
		ret = vos_utask_destroy(&a.t);
		break;
	case VOS_TASK_IOCMD_RETURN:
		ret = vos_utask_return(&a.t);
		out = false;
		break;
	case VOS_TASK_IOCMD_RESUME:
		ret = vos_utask_resume(&a.t);
		out = false;
		break;
	case VOS_TASK_IOCMD_CONVERT_HDL:
		ret = vos_utask_convert_hdl(&a.t);
		break;
	case VOS_TASK_IOCMD_SET_PRIORITY:
		ret = vos_utask_set_priority(&a.p);
		out = false;
		break;
	default:
		return -ENOTTY;
	}
	if (ret)
		return ret;
	return out && copy_to_user(uarg, &a, sz) ? -EFAULT : 0;
}

static long ioc_perf(unsigned int cmd, void __user *uarg)
{
	VOS_PERF_IOARG a;
	VOS_TICK t;

	switch (cmd) {
	case VOS_PERF_IOCMD_MARK:
		memset(&a, 0, sizeof(a));
		vos_perf_mark(&t);
		a.tick = t;
		return copy_to_user(uarg, &a, sizeof(a)) ? -EFAULT : 0;
	case VOS_PERF_IOCMD_LIST_MARK:
		if (copy_from_user(&a, uarg, sizeof(a)))
			return -EFAULT;
		a.name[sizeof(a.name) - 1] = '\0';
		vos_perf_list_mark(a.name, a.line_no, a.cus_val);
		return 0;
	case VOS_PERF_IOCMD_LIST_DUMP:
		vos_perf_list_dump();
		return 0;
	case VOS_PERF_IOCMD_LIST_RESET:
		vos_perf_list_reset();
		return 0;
	}
	return -ENOTTY;
}

static long ioc_cpu(unsigned int cmd, void __user *uarg)
{
	switch (cmd) {
	case VOS_CPU_IOCMD_DCACHE_SYNC: {
		VOS_CPU_IOARG a;

		if (copy_from_user(&a, uarg, sizeof(a)))
			return -EFAULT;
		if (a.is_vb)
			vos_cpu_dcache_sync_vb(a.vaddr, a.len, a.dir);
		else
			vos_cpu_dcache_sync(a.vaddr, a.len, a.dir);
		return 0;
	}
	case VOS_CPU_IOCMD_GET_PHY_ADDR: {
		VOS_CPU_IOARG_VA_PA a;

		if (copy_from_user(&a, uarg, sizeof(a)))
			return -EFAULT;
		a.paddr = vos_cpu_get_phy_addr(a.vaddr);
		return copy_to_user(uarg, &a, sizeof(a)) ? -EFAULT : 0;
	}
	case VOS_CPU_IOCMD_SYNC_CPU: {
		VOS_CPU_IOARG_SYNC_CPU a;

		if (copy_from_user(&a, uarg, sizeof(a)))
			return -EFAULT;
		return vos_cpu_dcache_sync_by_cpu(a.vaddr, a.len, a.dir, a.cpu_id) ? -EINVAL : 0;
	}
	}
	return -ENOTTY;
}

static long vos_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)(uintptr_t)arg;

	if (_IOC_TYPE(cmd) != VOS_IOCTL_MAGIC)
		return -ENOTTY;

	switch (_IOC_NR(cmd)) {
	case 0 ... 5:
		return ioc_flag(cmd, uarg);
	case 6:
		if (cmd != VOS_FLAG_IOCMD_INFO)
			break;
		return ioc_info(uarg, vos_flag_max_cnt(), vos_flag_used_cnt());
	case 14:
		if (cmd != VOS_SEM_IOCMD_INFO)
			break;
		return ioc_info(uarg, vos_sem_max_cnt(), vos_sem_used_cnt());
	case 28:
		if (cmd != VOS_TASK_IOCMD_INFO)
			break;
		return ioc_info(uarg, vos_task_max_cnt(), vos_task_used_cnt());
	case 10 ... 13:
		return ioc_sem(cmd, uarg);
	case 20 ... 27:
		return ioc_task(cmd, uarg);
	case 30 ... 33:
		return ioc_perf(cmd, uarg);
	case 40 ... 42:
		return ioc_cpu(cmd, uarg);
	case 50:
		if (cmd != VOS_DEBUG_IOCMD_HALT)
			break;
		if (!capable(CAP_SYS_BOOT))
			return -EPERM;
		kernel_halt();
		return 0;
	}
	if (vos_ioctl_debug_level >= 2)
		pr_warn("nvt_vos: unknown ioctl 0x%08x\n", cmd);
	return -ENOTTY;
}

static int vos_open(struct inode *inode, struct file *filp)
{
	return 0;
}

static int vos_release(struct inode *inode, struct file *filp)
{
	return 0;
}

static const struct file_operations vos_fops = {
	.owner = THIS_MODULE,
	.open = vos_open,
	.release = vos_release,
	.unlocked_ioctl = vos_ioctl,
	.llseek = noop_llseek,
};

int vos_ioctl_init(void)
{
	int ret;

	ret = vos_alloc_chrdev_region(&vos_devt, 1, KWRAP_NAME);
	if (ret)
		return ret;
	cdev_init(&vos_cdev, &vos_fops);
	vos_cdev.owner = THIS_MODULE;
	ret = cdev_add(&vos_cdev, vos_devt, 1);
	if (ret)
		goto err_region;
	vos_class = class_create(THIS_MODULE, KWRAP_NAME);
	if (IS_ERR(vos_class)) {
		ret = PTR_ERR(vos_class);
		goto err_cdev;
	}
	vos_device = device_create(vos_class, NULL, vos_devt, NULL, KWRAP_NAME);
	if (IS_ERR(vos_device)) {
		ret = PTR_ERR(vos_device);
		goto err_class;
	}
	return 0;

err_class:
	class_destroy(vos_class);
err_cdev:
	cdev_del(&vos_cdev);
err_region:
	vos_unregister_chrdev_region(vos_devt, 1);
	pr_err("nvt_vos: cannot create /dev/%s: %d\n", KWRAP_NAME, ret);
	return ret;
}

void vos_ioctl_exit(void)
{
	device_destroy(vos_class, vos_devt);
	class_destroy(vos_class);
	cdev_del(&vos_cdev);
	vos_unregister_chrdev_region(vos_devt, 1);
}
