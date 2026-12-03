// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103, with NA51068's user ABI (vpd_abi68.c) in front of
 * the ioctl handler.
 */
#include <linux/fs.h>
long vpd68_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
#define VPD_IOCTL_ENTRY vpd68_ioctl
#include "../../na51103/vpd/vpd_main.c"

/* the shared handler, for the front */
long vpd103_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return vpd_ioctl(file, cmd, arg);
}
