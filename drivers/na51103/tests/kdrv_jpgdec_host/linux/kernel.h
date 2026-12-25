/* SPDX-License-Identifier: GPL-2.0 */
/* Host stand-in for the kernel headers kdrv_jpgdec's IJG port includes. */
#ifndef KDRV_JPGDEC_HOST_LINUX_H
#define KDRV_JPGDEC_HOST_LINUX_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define GFP_KERNEL	0
#define GFP_ATOMIC	1
/*
 * functions, not macros: jinclude.h maps malloc/free onto these. The
 * host_kmalloc_fail-th kmalloc / kzalloc from now fails (0: none).
 */
extern int host_kmalloc_fail;
static inline void *kmalloc(size_t size, int flags)
{
	(void)flags;
	if (host_kmalloc_fail && !--host_kmalloc_fail)
		return NULL;
	return malloc(size);
}
static inline void *kzalloc(size_t size, int flags)
{
	void *p = kmalloc(size, flags);

	return p ? memset(p, 0, size) : NULL;
}
static inline void kfree(const void *p) { free((void *)p); }
static inline void *vmalloc(size_t size) { return malloc(size); }
static inline void vfree(const void *p) { free((void *)p); }
#define printk(...)		fprintf(stderr, __VA_ARGS__)
#ifndef unlikely
#define unlikely(x)		(x)
#endif
#endif
