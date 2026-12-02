/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Bounded sscanf for kernel code.
 *
 * Like sscanf, except that %s and %c take two arguments, the buffer and its
 * size in bytes (unsigned int); a field that does not fit stops the scan.
 * %[set] takes the buffer only, so it needs a field width (the buffer
 * holds width + 1 bytes); %[set] without one stops the scan. Supported: %d %i %u %o %x %X %p %n %s %c
 * %[...], the h hh l ll q modifiers, field widths and '*'. No floating
 * point. Returns the number of fields stored, or -1 if the input ended
 * before the first conversion.
 */
#ifndef _VOS_LIBC_STDIO_H_
#define _VOS_LIBC_STDIO_H_

#include <stdarg.h>

int sscanf_s(const char *buf, const char *fmt, ...);
int vsscanf_s(const char *buf, const char *fmt, va_list args);

#endif /* _VOS_LIBC_STDIO_H_ */
