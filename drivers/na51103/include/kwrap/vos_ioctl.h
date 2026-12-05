/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/nvt_vos user-space ABI. The structures are the NS02501 SDK's, so
 * the sizes (and with them the command numbers) follow the width: the
 * comments give AArch32 / AArch64 (vendor kwrap 1.01.005 / 1.02.013).
 *
 * Return values: 0 on success; -EFAULT for a bad pointer; E_ID/E_PAR-style
 * negative values from the VOS call; E_TMOUT (-85, errno 85) when a timed
 * wait expires; -ERESTARTSYS (EINTR in user space) when an interruptible
 * wait is interrupted. Timeouts are in milliseconds, -1 waits forever.
 */
#ifndef _VOS_IOCTL_ABI_H_
#define _VOS_IOCTL_ABI_H_

#include <kwrap/nvt_type.h>
#include <kwrap/ioctl.h>

#define VOS_IOCTL_DEV_NAME	"nvt_vos"
#define VOS_IOCTL_MAGIC		'V'

#define VOS_FLAG_NAME_SIZE	32
#define VOS_SEM_NAME_SIZE	32
#define VOS_TASK_NAME_SIZE	16
#define VOS_PERF_NAME_SIZE	16

typedef struct {
	unsigned long id;		/* in (out for CREATE) */
	unsigned long mode;		/* WAIT: TWF_* */
	unsigned long bits;		/* SET/CLR/WAIT/CHK in; WAIT/CHK out */
	T_CFLG init_pattern;		/* CREATE: iflgptn */
	char name[VOS_FLAG_NAME_SIZE];	/* CREATE */
	int timeout_tick;		/* WAIT: msec, -1 forever */
	int interruptible;		/* WAIT */
} VOS_FLAG_IOARG;			/* 64 / 80 bytes */

typedef struct {
	int max_cnt;
	int used_cnt;
} VOS_FLAG_IOARG_INFO;			/* 8 bytes (AArch64 build only) */

typedef struct {
	char name[VOS_SEM_NAME_SIZE];	/* CREATE */
	int semid;			/* in (out for CREATE) */
	int init_cnt;			/* CREATE */
	int timeout_tick;		/* WAIT: msec, -1 forever */
	int interruptible;		/* WAIT */
} VOS_SEM_IOARG;			/* 48 bytes */

typedef struct {
	int max_cnt;
	int used_cnt;
} VOS_SEM_IOARG_INFO;			/* 8 bytes (AArch64 build only) */

typedef struct {
	unsigned long pthread_id;
	int drv_task_id;
} VOS_TASK_IOARG;			/* 8 / 16 bytes */

typedef struct {
	int max_cnt;
	int used_cnt;
} VOS_TASK_IOARG_INFO;			/* 8 bytes (AArch64 build only) */

typedef struct {
	char name[VOS_TASK_NAME_SIZE];
	int drv_task_id;
	int vos_prio;
	void *user_fp;
	void *user_parm;
	int user_stksize;
} VOS_TASK_IOARG_UINFO;			/* 36 / 48 bytes */

typedef struct {
	char name[VOS_TASK_NAME_SIZE];
	unsigned long pthread_id;
	unsigned long tid;		/* kernel thread id of the pthread */
	int drv_task_id;
	int vos_prio;
	void *user_fp;
	void *user_parm;
} VOS_TASK_IOARG_REG_N_RUN;		/* 40 / 56 bytes */

typedef struct {
	int drv_task_id;
	int vos_prio;
} VOS_TASK_IOARG_PRIORITY;		/* 8 bytes */

typedef struct {
	char name[VOS_PERF_NAME_SIZE];
	unsigned long line_no;
	unsigned long cus_val;
	unsigned long tick;		/* MARK: out */
} VOS_PERF_IOARG;			/* 28 / 40 bytes */

typedef struct {
	unsigned long vaddr;
	unsigned long len;
	unsigned int dir;		/* VOS_DMA_DIRECTION */
	unsigned int is_vb;		/* video buffer variant */
} VOS_CPU_IOARG;			/* 16 / 24 bytes */

typedef struct {
	unsigned long vaddr;
	unsigned long len;
	unsigned int dir;
	unsigned int cpu_id;
} VOS_CPU_IOARG_SYNC_CPU;		/* 16 / 24 bytes */

typedef struct {
	unsigned long vaddr;		/* in */
	unsigned long paddr;		/* out, VOS_ADDR_INVALID if not mapped */
} VOS_CPU_IOARG_VA_PA;			/* 8 / 16 bytes */

typedef struct {
	unsigned long reserved;
} VOS_DEBUG_IOARG;			/* 4 / 8 bytes */

#define VOS_FLAG_IOCMD_CREATE		_VOS_IOW(VOS_IOCTL_MAGIC,  0, VOS_FLAG_IOARG)	/* 0x40405600 / 0x40505600 */
#define VOS_FLAG_IOCMD_SET		_VOS_IOW(VOS_IOCTL_MAGIC,  1, VOS_FLAG_IOARG)	/* 0x40405601 / 0x40505601 */
#define VOS_FLAG_IOCMD_CLR		_VOS_IOW(VOS_IOCTL_MAGIC,  2, VOS_FLAG_IOARG)	/* 0x40405602 / 0x40505602 */
#define VOS_FLAG_IOCMD_WAIT		_VOS_IOWR(VOS_IOCTL_MAGIC, 3, VOS_FLAG_IOARG)	/* 0xC0405603 / 0xC0505603 */
#define VOS_FLAG_IOCMD_CHK		_VOS_IOWR(VOS_IOCTL_MAGIC, 4, VOS_FLAG_IOARG)	/* 0xC0405604 / 0xC0505604 */
#define VOS_FLAG_IOCMD_DESTROY		_VOS_IOWR(VOS_IOCTL_MAGIC, 5, VOS_FLAG_IOARG)	/* 0xC0405605 / 0xC0505605 */
#define VOS_FLAG_IOCMD_INFO		_VOS_IOWR(VOS_IOCTL_MAGIC, 6, VOS_FLAG_IOARG_INFO)	/* 0xC0085606 */

#define VOS_SEM_IOCMD_CREATE		_VOS_IOW(VOS_IOCTL_MAGIC, 10, VOS_SEM_IOARG)	/* 0x4030560A */
#define VOS_SEM_IOCMD_WAIT		_VOS_IOW(VOS_IOCTL_MAGIC, 11, VOS_SEM_IOARG)	/* 0x4030560B */
#define VOS_SEM_IOCMD_SIG		_VOS_IOW(VOS_IOCTL_MAGIC, 12, VOS_SEM_IOARG)	/* 0x4030560C */
#define VOS_SEM_IOCMD_DESTROY		_VOS_IOW(VOS_IOCTL_MAGIC, 13, VOS_SEM_IOARG)	/* 0x4030560D */
#define VOS_SEM_IOCMD_INFO		_VOS_IOW(VOS_IOCTL_MAGIC, 14, VOS_SEM_IOARG_INFO)	/* 0x4008560E */

#define VOS_TASK_IOCMD_REG_N_RUN	_VOS_IOW(VOS_IOCTL_MAGIC, 20, VOS_TASK_IOARG_REG_N_RUN)	/* 0x40285614 / 0x40385614 */
#define VOS_TASK_IOCMD_DESTROY		_VOS_IOW(VOS_IOCTL_MAGIC, 21, VOS_TASK_IOARG)		/* 0x40085615 / 0x40105615 */
#define VOS_TASK_IOCMD_RETURN		_VOS_IOW(VOS_IOCTL_MAGIC, 22, VOS_TASK_IOARG)		/* 0x40085616 / 0x40105616 */
#define VOS_TASK_IOCMD_RESUME		_VOS_IOW(VOS_IOCTL_MAGIC, 23, VOS_TASK_IOARG)		/* 0x40085617 / 0x40105617 */
#define VOS_TASK_IOCMD_CONVERT_HDL	_VOS_IOW(VOS_IOCTL_MAGIC, 24, VOS_TASK_IOARG)		/* 0x40085618 / 0x40105618 */
#define VOS_TASK_IOCMD_SET_UINFO	_VOS_IOW(VOS_IOCTL_MAGIC, 25, VOS_TASK_IOARG_UINFO)	/* 0x40245619 / 0x40305619 */
#define VOS_TASK_IOCMD_GET_UINFO	_VOS_IOW(VOS_IOCTL_MAGIC, 26, VOS_TASK_IOARG_UINFO)	/* 0x4024561A / 0x4030561A */
#define VOS_TASK_IOCMD_SET_PRIORITY	_VOS_IOW(VOS_IOCTL_MAGIC, 27, VOS_TASK_IOARG_PRIORITY)	/* 0x4008561B */
#define VOS_TASK_IOCMD_INFO		_VOS_IOW(VOS_IOCTL_MAGIC, 28, VOS_TASK_IOARG_INFO)	/* 0x4008561C */

#define VOS_PERF_IOCMD_MARK		_VOS_IOW(VOS_IOCTL_MAGIC, 30, VOS_PERF_IOARG)	/* 0x401C561E / 0x4028561E */
#define VOS_PERF_IOCMD_LIST_MARK	_VOS_IOW(VOS_IOCTL_MAGIC, 31, VOS_PERF_IOARG)	/* 0x401C561F / 0x4028561F */
#define VOS_PERF_IOCMD_LIST_DUMP	_VOS_IOW(VOS_IOCTL_MAGIC, 32, VOS_PERF_IOARG)	/* 0x401C5620 / 0x40285620 */
#define VOS_PERF_IOCMD_LIST_RESET	_VOS_IOW(VOS_IOCTL_MAGIC, 33, VOS_PERF_IOARG)	/* 0x401C5621 / 0x40285621 */

#define VOS_CPU_IOCMD_DCACHE_SYNC	_VOS_IOW(VOS_IOCTL_MAGIC, 40, VOS_CPU_IOARG)		/* 0x40105628 / 0x40185628 */
#define VOS_CPU_IOCMD_GET_PHY_ADDR	_VOS_IOW(VOS_IOCTL_MAGIC, 41, VOS_CPU_IOARG_VA_PA)	/* 0x40085629 / 0x40105629 */
#define VOS_CPU_IOCMD_SYNC_CPU		_VOS_IOW(VOS_IOCTL_MAGIC, 42, VOS_CPU_IOARG_SYNC_CPU)	/* 0x4010562A / 0x4018562A */

#define VOS_DEBUG_IOCMD_HALT		_VOS_IOW(VOS_IOCTL_MAGIC, 50, VOS_DEBUG_IOARG)	/* 0x40045632 / 0x40085632 */

#endif /* _VOS_IOCTL_ABI_H_ */
