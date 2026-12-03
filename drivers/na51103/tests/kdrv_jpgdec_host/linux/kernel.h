/* SPDX-License-Identifier: GPL-2.0 */
/* Host stand-in for the kernel headers kdrv_jpgdec's IJG port includes. */
#ifndef KDRV_JPGDEC_HOST_LINUX_H
#define KDRV_JPGDEC_HOST_LINUX_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define GFP_KERNEL	0
#define GFP_ATOMIC	1
/* functions, not macros: jinclude.h maps malloc/free onto these */
static inline void *kmalloc(size_t size, int flags) { (void)flags; return malloc(size); }
static inline void kfree(const void *p) { free((void *)p); }
static inline void *vmalloc(size_t size) { return malloc(size); }
static inline void vfree(const void *p) { free((void *)p); }
#define printk(...)		fprintf(stderr, __VA_ARGS__)
#ifndef unlikely
#define unlikely(x)		(x)
#endif
#endif
