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
#include <linux/mutex.h>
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
#include <nvt_compat.h>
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

/*
 * Held from a create until its id has reached the caller, and by the calls
 * that free an id, so the cleanup after a failed copy destroys the object
 * that create made.
 */
static DEFINE_MUTEX(ioc_id_lock);

/* interrupted waits restart or become EINTR in user space */
static long wait_result(int ret)
{
	return ret == E_RLWAI ? -ERESTARTSYS : ret;
}

/*
 * Arguments in and out. Native callers use the structures of vos_ioctl.h;
 * 32-bit callers on the AArch64 kernel (compat) the AArch32 layouts below,
 * converted here so that one core serves both.
 */
enum vos_kind { K_FLAG, K_TASK, K_UINFO, K_REG, K_PRIO, K_PERF, K_CPU, K_VAPA };

#if NVT_HAVE_COMPAT
struct vos_flag_ioarg32 {
	compat_ulong_t id, mode, bits;
	struct {
		compat_uptr_t exinf;
		u32 flgatr;
		u32 iflgptn;
	} init_pattern;
	char name[VOS_FLAG_NAME_SIZE];
	int timeout_tick;
	int interruptible;
};
struct vos_task_ioarg32 {
	compat_ulong_t pthread_id;
	int drv_task_id;
};
struct vos_uinfo32 {
	char name[VOS_TASK_NAME_SIZE];
	int drv_task_id, vos_prio;
	compat_uptr_t user_fp, user_parm;
	int user_stksize;
};
struct vos_reg32 {
	char name[VOS_TASK_NAME_SIZE];
	compat_ulong_t pthread_id, tid;
	int drv_task_id, vos_prio;
	compat_uptr_t user_fp, user_parm;
};
struct vos_perf32 {
	char name[VOS_PERF_NAME_SIZE];
	compat_ulong_t line_no, cus_val, tick;
};
struct vos_cpu32 {			/* VOS_CPU_IOARG and _SYNC_CPU */
	compat_ulong_t vaddr, len;
	u32 dir, last;
};
struct vos_vapa32 {
	compat_ulong_t vaddr, paddr;
};
NVT_COMPAT_SIZE(struct vos_flag_ioarg32, 64);
NVT_COMPAT_OFFSET(struct vos_flag_ioarg32, name, 24);
NVT_COMPAT_SIZE(struct vos_task_ioarg32, 8);
NVT_COMPAT_SIZE(struct vos_uinfo32, 36);
NVT_COMPAT_SIZE(struct vos_reg32, 40);
NVT_COMPAT_SIZE(struct vos_perf32, 28);
NVT_COMPAT_SIZE(struct vos_cpu32, 16);
NVT_COMPAT_SIZE(struct vos_vapa32, 8);

static const size_t kind32_size[] = {
	[K_FLAG] = sizeof(struct vos_flag_ioarg32), [K_TASK] = sizeof(struct vos_task_ioarg32),
	[K_UINFO] = sizeof(struct vos_uinfo32), [K_REG] = sizeof(struct vos_reg32),
	[K_PRIO] = sizeof(VOS_TASK_IOARG_PRIORITY), [K_PERF] = sizeof(struct vos_perf32),
	[K_CPU] = sizeof(struct vos_cpu32), [K_VAPA] = sizeof(struct vos_vapa32),
};

static void kind_from32(enum vos_kind k, void *dst, const void *src)
{
	switch (k) {
	case K_FLAG: {
		const struct vos_flag_ioarg32 *s = src;
		VOS_FLAG_IOARG *d = dst;

		d->id = s->id;
		d->mode = s->mode;
		d->bits = s->bits;
		d->init_pattern.exinf = compat_ptr(s->init_pattern.exinf);
		d->init_pattern.flgatr = s->init_pattern.flgatr;
		d->init_pattern.iflgptn = s->init_pattern.iflgptn;
		memcpy(d->name, s->name, sizeof(d->name));
		d->timeout_tick = s->timeout_tick;
		d->interruptible = s->interruptible;
		break;
	}
	case K_TASK: {
		const struct vos_task_ioarg32 *s = src;
		VOS_TASK_IOARG *d = dst;

		d->pthread_id = s->pthread_id;
		d->drv_task_id = s->drv_task_id;
		break;
	}
	case K_UINFO: {
		const struct vos_uinfo32 *s = src;
		VOS_TASK_IOARG_UINFO *d = dst;

		memcpy(d->name, s->name, sizeof(d->name));
		d->drv_task_id = s->drv_task_id;
		d->vos_prio = s->vos_prio;
		d->user_fp = compat_ptr(s->user_fp);
		d->user_parm = compat_ptr(s->user_parm);
		d->user_stksize = s->user_stksize;
		break;
	}
	case K_REG: {
		const struct vos_reg32 *s = src;
		VOS_TASK_IOARG_REG_N_RUN *d = dst;

		memcpy(d->name, s->name, sizeof(d->name));
		d->pthread_id = s->pthread_id;
		d->tid = s->tid;
		d->drv_task_id = s->drv_task_id;
		d->vos_prio = s->vos_prio;
		d->user_fp = compat_ptr(s->user_fp);
		d->user_parm = compat_ptr(s->user_parm);
		break;
	}
	case K_PRIO:
		memcpy(dst, src, sizeof(VOS_TASK_IOARG_PRIORITY));
		break;
	case K_PERF: {
		const struct vos_perf32 *s = src;
		VOS_PERF_IOARG *d = dst;

		memcpy(d->name, s->name, sizeof(d->name));
		d->line_no = s->line_no;
		d->cus_val = s->cus_val;
		d->tick = s->tick;
		break;
	}
	case K_CPU: {			/* VOS_CPU_IOARG and _SYNC_CPU alike */
		const struct vos_cpu32 *s = src;
		VOS_CPU_IOARG *d = dst;

		d->vaddr = s->vaddr;
		d->len = s->len;
		d->dir = s->dir;
		d->is_vb = s->last;
		break;
	}
	case K_VAPA: {
		const struct vos_vapa32 *s = src;
		VOS_CPU_IOARG_VA_PA *d = dst;

		d->vaddr = s->vaddr;
		d->paddr = s->paddr;
		break;
	}
	}
}

static void kind_to32(enum vos_kind k, void *dst, const void *src)
{
	switch (k) {
	case K_FLAG: {
		const VOS_FLAG_IOARG *s = src;
		struct vos_flag_ioarg32 *d = dst;

		d->id = s->id;
		d->mode = s->mode;
		d->bits = s->bits;
		d->init_pattern.exinf = ptr_to_compat(s->init_pattern.exinf);
		d->init_pattern.flgatr = s->init_pattern.flgatr;
		d->init_pattern.iflgptn = s->init_pattern.iflgptn;
		memcpy(d->name, s->name, sizeof(d->name));
		d->timeout_tick = s->timeout_tick;
		d->interruptible = s->interruptible;
		break;
	}
	case K_TASK: {
		const VOS_TASK_IOARG *s = src;
		struct vos_task_ioarg32 *d = dst;

		d->pthread_id = s->pthread_id;
		d->drv_task_id = s->drv_task_id;
		break;
	}
	case K_UINFO: {
		const VOS_TASK_IOARG_UINFO *s = src;
		struct vos_uinfo32 *d = dst;

		memcpy(d->name, s->name, sizeof(d->name));
		d->drv_task_id = s->drv_task_id;
		d->vos_prio = s->vos_prio;
		d->user_fp = ptr_to_compat(s->user_fp);
		d->user_parm = ptr_to_compat(s->user_parm);
		d->user_stksize = s->user_stksize;
		break;
	}
	case K_REG: {
		const VOS_TASK_IOARG_REG_N_RUN *s = src;
		struct vos_reg32 *d = dst;

		memcpy(d->name, s->name, sizeof(d->name));
		d->pthread_id = s->pthread_id;
		d->tid = s->tid;
		d->drv_task_id = s->drv_task_id;
		d->vos_prio = s->vos_prio;
		d->user_fp = ptr_to_compat(s->user_fp);
		d->user_parm = ptr_to_compat(s->user_parm);
		break;
	}
	case K_PRIO:
		memcpy(dst, src, sizeof(VOS_TASK_IOARG_PRIORITY));
		break;
	case K_PERF: {
		const VOS_PERF_IOARG *s = src;
		struct vos_perf32 *d = dst;

		memcpy(d->name, s->name, sizeof(d->name));
		d->line_no = s->line_no;
		d->cus_val = s->cus_val;
		d->tick = s->tick;
		break;
	}
	case K_CPU: {
		const VOS_CPU_IOARG *s = src;
		struct vos_cpu32 *d = dst;

		d->vaddr = s->vaddr;
		d->len = s->len;
		d->dir = s->dir;
		d->last = s->is_vb;
		break;
	}
	case K_VAPA: {
		const VOS_CPU_IOARG_VA_PA *s = src;
		struct vos_vapa32 *d = dst;

		d->vaddr = s->vaddr;
		/* VOS_ADDR_INVALID stays all ones; DRAM is below 4 GiB */
		d->paddr = s->paddr == VOS_ADDR_INVALID ? 0xffffffffu : (compat_ulong_t)s->paddr;
		break;
	}
	}
}
#endif

/* copy the caller's argument into the native structure k (ksz bytes) */
static int arg_in(void *k, const void __user *u, size_t ksz, enum vos_kind kind, bool compat)
{
#if NVT_HAVE_COMPAT
	if (compat) {
		unsigned char b[64];

		if (copy_from_user(b, u, kind32_size[kind]))
			return -EFAULT;
		memset(k, 0, ksz);
		kind_from32(kind, k, b);
		return 0;
	}
#endif
	return copy_from_user(k, u, ksz) ? -EFAULT : 0;
}

static int arg_out(void __user *u, const void *k, size_t ksz, enum vos_kind kind, bool compat)
{
#if NVT_HAVE_COMPAT
	if (compat) {
		unsigned char b[64];

		memset(b, 0, sizeof(b));
		kind_to32(kind, b, k);
		return copy_to_user(u, b, kind32_size[kind]) ? -EFAULT : 0;
	}
#endif
	return copy_to_user(u, k, ksz) ? -EFAULT : 0;
}

/* VOS_{FLAG,SEM,TASK}_IOCMD_INFO: table size and objects in use */
static long ioc_info(void __user *uarg, int max_cnt, int used_cnt)
{
	VOS_FLAG_IOARG_INFO a = { .max_cnt = max_cnt, .used_cnt = used_cnt };

	return copy_to_user(uarg, &a, sizeof(a)) ? -EFAULT : 0;
}

static long ioc_flag(unsigned int cmd, void __user *uarg, bool compat)
{
	VOS_FLAG_IOARG a;
	ID id;
	long ret;

	if (arg_in(&a, uarg, sizeof(a), K_FLAG, compat))
		return -EFAULT;
	a.name[sizeof(a.name) - 1] = '\0';

	switch (cmd) {
	case VOS_FLAG_IOCMD_CREATE:
		mutex_lock(&ioc_id_lock);
		ret = vos_flag_create(&id, &a.init_pattern, a.name);
		if (!ret) {
			a.id = id;
			if (arg_out(uarg, &a, sizeof(a), K_FLAG, compat)) {
				vos_flag_destroy(id);
				ret = -EFAULT;
			}
		}
		mutex_unlock(&ioc_id_lock);
		return ret;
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
		if (arg_out(uarg, &a, sizeof(a), K_FLAG, compat))
			return -EFAULT;
		return ret;
	}
	case VOS_FLAG_IOCMD_CHK:
		a.bits = vos_flag_chk(a.id, a.bits);
		break;
	case VOS_FLAG_IOCMD_DESTROY:
		mutex_lock(&ioc_id_lock);
		ret = vos_flag_destroy(a.id);
		mutex_unlock(&ioc_id_lock);
		return ret;
	default:
		return -ENOTTY;
	}
	return arg_out(uarg, &a, sizeof(a), K_FLAG, compat);
}

static long ioc_sem(unsigned int cmd, void __user *uarg)
{
	VOS_SEM_IOARG a;
	long ret = 0;
	ID id;

	if (copy_from_user(&a, uarg, sizeof(a)))
		return -EFAULT;
	a.name[sizeof(a.name) - 1] = '\0';

	switch (cmd) {
	case VOS_SEM_IOCMD_CREATE:
		mutex_lock(&ioc_id_lock);
		if (vos_sem_create(&id, a.init_cnt, a.name)) {
			ret = -ENOMEM;
		} else {
			a.semid = id;
			if (copy_to_user(uarg, &a, sizeof(a))) {
				vos_sem_destroy(id);
				ret = -EFAULT;
			}
		}
		mutex_unlock(&ioc_id_lock);
		return ret;
	case VOS_SEM_IOCMD_WAIT:
		/*
		 * The caller is a process: a fatal signal ends a wait that
		 * ignores the others, so a killed process can exit.
		 */
		return wait_result(vos_sem_wait_common(a.semid, vos_util_msec_to_tick(a.timeout_tick),
						       a.interruptible ? TASK_INTERRUPTIBLE :
						       TASK_KILLABLE | TASK_NOLOAD));
	case VOS_SEM_IOCMD_SIG:
		vos_sem_sig(a.semid);
		return 0;
	case VOS_SEM_IOCMD_DESTROY:
		mutex_lock(&ioc_id_lock);
		vos_sem_destroy(a.semid);
		mutex_unlock(&ioc_id_lock);
		return 0;
	}
	return -ENOTTY;
}

static long ioc_task(unsigned int cmd, void __user *uarg, bool compat)
{
	union {
		VOS_TASK_IOARG t;
		VOS_TASK_IOARG_UINFO u;
		VOS_TASK_IOARG_REG_N_RUN r;
		VOS_TASK_IOARG_PRIORITY p;
	} a;
	size_t sz = _IOC_SIZE(cmd);
	enum vos_kind kind;
	bool out = true, ids;
	int ret;

	switch (cmd) {
	case VOS_TASK_IOCMD_SET_UINFO:
	case VOS_TASK_IOCMD_GET_UINFO:
		kind = K_UINFO;
		break;
	case VOS_TASK_IOCMD_REG_N_RUN:
		kind = K_REG;
		break;
	case VOS_TASK_IOCMD_SET_PRIORITY:
		kind = K_PRIO;
		break;
	default:
		kind = K_TASK;
		break;
	}
	if (sz > sizeof(a) || arg_in(&a, uarg, sz, kind, compat))
		return -EFAULT;

	ids = cmd == VOS_TASK_IOCMD_SET_UINFO || cmd == VOS_TASK_IOCMD_DESTROY ||
	      cmd == VOS_TASK_IOCMD_RETURN;
	if (ids)
		mutex_lock(&ioc_id_lock);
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
		ret = -ENOTTY;
		break;
	}
	if (!ret && out && arg_out(uarg, &a, sz, kind, compat)) {
		if (cmd == VOS_TASK_IOCMD_SET_UINFO) {
			VOS_TASK_IOARG t = { .drv_task_id = a.u.drv_task_id };

			vos_utask_destroy(&t);
		}
		ret = -EFAULT;
	}
	if (ids)
		mutex_unlock(&ioc_id_lock);
	return ret;
}

static long ioc_perf(unsigned int cmd, void __user *uarg, bool compat)
{
	VOS_PERF_IOARG a;
	VOS_TICK t;

	switch (cmd) {
	case VOS_PERF_IOCMD_MARK:
		memset(&a, 0, sizeof(a));
		vos_perf_mark(&t);
		a.tick = t;
		return arg_out(uarg, &a, sizeof(a), K_PERF, compat);
	case VOS_PERF_IOCMD_LIST_MARK:
		if (arg_in(&a, uarg, sizeof(a), K_PERF, compat))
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

static long ioc_cpu(unsigned int cmd, void __user *uarg, bool compat)
{
	switch (cmd) {
	case VOS_CPU_IOCMD_DCACHE_SYNC: {
		VOS_CPU_IOARG a;

		if (arg_in(&a, uarg, sizeof(a), K_CPU, compat))
			return -EFAULT;
		if (a.is_vb)
			vos_cpu_dcache_sync_vb(a.vaddr, a.len, a.dir);
		else
			vos_cpu_dcache_sync(a.vaddr, a.len, a.dir);
		return 0;
	}
	case VOS_CPU_IOCMD_GET_PHY_ADDR: {
		VOS_CPU_IOARG_VA_PA a;

		if (arg_in(&a, uarg, sizeof(a), K_VAPA, compat))
			return -EFAULT;
		a.paddr = vos_cpu_get_phy_addr(a.vaddr);
		return arg_out(uarg, &a, sizeof(a), K_VAPA, compat);
	}
	case VOS_CPU_IOCMD_SYNC_CPU: {
		VOS_CPU_IOARG_SYNC_CPU a;

		/* the same layout as VOS_CPU_IOARG (cpu_id in is_vb's place) */
		BUILD_BUG_ON(sizeof(a) != sizeof(VOS_CPU_IOARG));
		if (arg_in(&a, uarg, sizeof(a), K_CPU, compat))
			return -EFAULT;
		return vos_cpu_dcache_sync_by_cpu(a.vaddr, a.len, a.dir, a.cpu_id) ? -EINVAL : 0;
	}
	}
	return -ENOTTY;
}

/* cmd: the native number (a compat caller's is mapped by vos_compat_ioctl) */
static long vos_do_ioctl(unsigned int cmd, void __user *uarg, bool compat)
{
	if (_IOC_TYPE(cmd) != VOS_IOCTL_MAGIC)
		return -ENOTTY;

	switch (_IOC_NR(cmd)) {
	case 0 ... 5:
		return ioc_flag(cmd, uarg, compat);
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
		return ioc_task(cmd, uarg, compat);
	case 30 ... 33:
		return ioc_perf(cmd, uarg, compat);
	case 40 ... 42:
		return ioc_cpu(cmd, uarg, compat);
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

static long vos_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	return vos_do_ioctl(cmd, (void __user *)(uintptr_t)arg, false);
}

#if NVT_HAVE_COMPAT
/*
 * 32-bit callers: the AArch32 numbers (vendor kwrap 1.01.005) carry the
 * AArch32 sizes; each is mapped to the native command of the same nr
 * and direction, the argument converted on the way (arg_in/arg_out).
 */
static const unsigned int vos_native_cmds[] = {
	VOS_FLAG_IOCMD_CREATE, VOS_FLAG_IOCMD_SET, VOS_FLAG_IOCMD_CLR, VOS_FLAG_IOCMD_WAIT,
	VOS_FLAG_IOCMD_CHK, VOS_FLAG_IOCMD_DESTROY, VOS_FLAG_IOCMD_INFO,
	VOS_SEM_IOCMD_CREATE, VOS_SEM_IOCMD_WAIT, VOS_SEM_IOCMD_SIG, VOS_SEM_IOCMD_DESTROY,
	VOS_SEM_IOCMD_INFO,
	VOS_TASK_IOCMD_REG_N_RUN, VOS_TASK_IOCMD_DESTROY, VOS_TASK_IOCMD_RETURN,
	VOS_TASK_IOCMD_RESUME, VOS_TASK_IOCMD_CONVERT_HDL, VOS_TASK_IOCMD_SET_UINFO,
	VOS_TASK_IOCMD_GET_UINFO, VOS_TASK_IOCMD_SET_PRIORITY, VOS_TASK_IOCMD_INFO,
	VOS_PERF_IOCMD_MARK, VOS_PERF_IOCMD_LIST_MARK, VOS_PERF_IOCMD_LIST_DUMP,
	VOS_PERF_IOCMD_LIST_RESET,
	VOS_CPU_IOCMD_DCACHE_SYNC, VOS_CPU_IOCMD_GET_PHY_ADDR, VOS_CPU_IOCMD_SYNC_CPU,
	VOS_DEBUG_IOCMD_HALT,
};

/* the AArch32 size of a command's argument */
static size_t vos_size32(unsigned int nr)
{
	switch (nr) {
	case 0 ... 5:	return sizeof(struct vos_flag_ioarg32);
	case 6:
	case 14:
	case 28:	return sizeof(VOS_FLAG_IOARG_INFO);
	case 10 ... 13:	return sizeof(VOS_SEM_IOARG);
	case 20:	return sizeof(struct vos_reg32);
	case 21 ... 24:	return sizeof(struct vos_task_ioarg32);
	case 25:
	case 26:	return sizeof(struct vos_uinfo32);
	case 27:	return sizeof(VOS_TASK_IOARG_PRIORITY);
	case 30 ... 33:	return sizeof(struct vos_perf32);
	case 40:
	case 42:	return sizeof(struct vos_cpu32);
	case 41:	return sizeof(struct vos_vapa32);
	case 50:	return sizeof(compat_ulong_t);
	}
	return 0;
}

static long vos_compat_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(vos_native_cmds); i++) {
		unsigned int n = vos_native_cmds[i];

		if (_IOC_NR(n) == _IOC_NR(cmd) && _IOC_DIR(n) == _IOC_DIR(cmd) &&
		    _IOC_TYPE(cmd) == VOS_IOCTL_MAGIC && _IOC_SIZE(cmd) == vos_size32(_IOC_NR(cmd)))
			return vos_do_ioctl(n, compat_ptr(arg), true);
	}
	if (vos_ioctl_debug_level >= 2)
		pr_warn("nvt_vos: unknown 32-bit ioctl 0x%08x\n", cmd);
	return -ENOTTY;
}
/* the AArch32 numbers these sizes give (vendor kwrap 1.01.005) */
static_assert(_IOWR('V', 3, struct vos_flag_ioarg32) == 0xC0405603);
static_assert(_IOW('V', 20, struct vos_reg32) == 0x40285614);
static_assert(_IOW('V', 25, struct vos_uinfo32) == 0x40245619);
static_assert(_IOW('V', 33, struct vos_perf32) == 0x401C5621);
static_assert(_IOW('V', 41, struct vos_vapa32) == 0x40085629);
#endif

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
	NVT_COMPAT_IOCTL(vos_compat_ioctl)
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
