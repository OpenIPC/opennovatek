/* SPDX-License-Identifier: GPL-2.0 */
/* ioctl number helpers usable from kernel and user space. */
#ifndef _VOS_KER_IOCTL_H_
#define _VOS_KER_IOCTL_H_

#if defined(__KERNEL__)
#include <asm/ioctl.h>
#else
#include <sys/ioctl.h>
#endif

#define _VOS_IO		_IO
#define _VOS_IOR	_IOR
#define _VOS_IOW	_IOW
#define _VOS_IOWR	_IOWR

#endif /* _VOS_KER_IOCTL_H_ */
