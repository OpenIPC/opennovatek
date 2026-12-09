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

long ms_pool_ioctl(unsigned int cmd, unsigned long arg);

/*
 * The request is converted in the kernel and handed to ms_pool_alloc() /
 * ms_pool_free() there (no address limit raised); the caller's structure
 * comes back with only the address changed, as the vendor's.
 */
long ms68_pool_ioctl(unsigned int cmd, unsigned long arg)
{
	ms_usr_alloc_info_t a, k;
	long r;

	if (cmd != USR68_MS_ALLOC_BUFFER && cmd != USR68_MS_FREE_BUFFER)
		return ms_pool_ioctl(cmd, arg);
	memset(&a, 0, sizeof(a));
	if (copy_from_user(&a.info, (void __user *)arg, sizeof(a.info)))
		return -EFAULT;
	k = a;
	if (cmd == USR68_MS_FREE_BUFFER)
		return ms_pool_free(&k);
	r = ms_pool_alloc(&k);
	if (r && r != -ENOMEM)
		return r;
	a.info.addr_pa = k.info.addr_pa;
	if (copy_to_user((void __user *)arg, &a.info, sizeof(a.info))) {
		if (!r)
			ms_pool_unalloc(&k);	/* the caller never learns the address */
		return -EFAULT;
	}
	return r;
}
