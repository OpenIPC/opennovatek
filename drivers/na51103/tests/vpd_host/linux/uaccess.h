/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Host stand-in for <linux/uaccess.h> (vpd_uaccess_test, vpd68_uaccess_test):
 * a simulated address space. Only [host_user_base, + host_user_size) is user
 * memory; everything else is the kernel's. As on the boards, access_ok()
 * and copy_{from,to}_user() accept user memory only, and there is no way
 * to raise the limit: no set_fs() / KERNEL_DS here, so code that needs one
 * does not build. Every refused access is counted.
 */
#ifndef VPD_HOST_UACCESS_H
#define VPD_HOST_UACCESS_H

#include <stddef.h>
#include <string.h>

#define __user
#define __force

static unsigned char *host_user_base;
static size_t host_user_size;
static int host_user_refused;	/* accesses refused (kernel addresses) */

static inline int host_user_ok(const void *p, size_t n)
{
	unsigned long a = (unsigned long)p, b = (unsigned long)host_user_base;

	return host_user_base && a >= b && n <= host_user_size && a - b <= host_user_size - n;
}

#define VERIFY_READ	0
#define VERIFY_WRITE	1
#define access_ok(p, n)	host_user_ok((const void *)(p), (n))

static inline unsigned long copy_from_user(void *to, const void __user *from, unsigned long n)
{
	if (!host_user_ok(from, n)) {
		host_user_refused++;
		memset(to, 0, n);
		return n;
	}
	memcpy(to, from, n);
	return 0;
}

static inline unsigned long copy_to_user(void __user *to, const void *from, unsigned long n)
{
	if (!host_user_ok(to, n)) {
		host_user_refused++;
		return n;
	}
	memcpy(to, from, n);
	return 0;
}

#define put_user(v, p) ({ __typeof__(*(p)) __pv = (v); copy_to_user((p), &__pv, sizeof(__pv)) ? -14 : 0; })
#define get_user(v, p) ({ __typeof__(*(p)) __gv; int __gr = copy_from_user(&__gv, (p), sizeof(__gv)) ? -14 : 0; (v) = __gv; __gr; })

#endif
