/* SPDX-License-Identifier: GPL-2.0 */
/* Host stand-in: the 5.10 interfaces (access_ok() with two arguments) */
#ifndef VPD_HOST_VERSION_H
#define VPD_HOST_VERSION_H
#define KERNEL_VERSION(a, b, c)	(((a) << 16) + ((b) << 8) + (c))
#define LINUX_VERSION_CODE	KERNEL_VERSION(5, 10, 0)
#endif
