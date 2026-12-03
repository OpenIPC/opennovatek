// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103, behind NA51068's USR_MS_ALLOC_BUFFER and
 * USR_MS_FREE_BUFFER: the SDK's 64-byte ms_usr_buffer_info_t, which is
 * NA51103's ms_usr_alloc_info_t without the owner name (left empty: the
 * pool's name is used).
 */
#define ms_pool_ioctl ms68_pool_ioctl
#include "../../na51103/ms/ms_main.c"
#undef ms_pool_ioctl
#include <kflow_common/vpd68.h>
#include <kflow_common/abi68_kcall.h>

long ms_pool_ioctl(unsigned int cmd, unsigned long arg);

long ms68_pool_ioctl(unsigned int cmd, unsigned long arg)
{
	ms_usr_alloc_info_t a;
	unsigned int cmd103;
	long r;

	if (cmd == USR68_MS_ALLOC_BUFFER)
		cmd103 = USR_MS_ALLOC_BUFFER;
	else if (cmd == USR68_MS_FREE_BUFFER)
		cmd103 = USR_MS_FREE_BUFFER;
	else
		return ms_pool_ioctl(cmd, arg);
	memset(&a, 0, sizeof(a));
	if (copy_from_user(&a.info, (void __user *)arg, sizeof(a.info)))
		return -EFAULT;
	r = ABI68_KCALL(ms_pool_ioctl(cmd103, (unsigned long)&a));
	if (copy_to_user((void __user *)arg, &a.info, sizeof(a.info)))
		return -EFAULT;
	return r;
}
