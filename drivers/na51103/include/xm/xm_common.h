/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmCommon: helpers exported to the other Xiongmai board drivers
 * (vendor module XmCommon.ko). All symbols are EXPORT_SYMBOL_GPL, with the
 * vendor's names and argument order.
 *
 * Nothing here takes a lock or sleeps unless stated, so the string helpers
 * may be called from any context.
 */
#ifndef XM_COMMON_H
#define XM_COMMON_H

#include <xm/xm_i2c.h>

#if defined(__KERNEL__) || defined(HOST_TEST)

#ifndef __user
#define __user
#endif

/*
 * Parse an XM GPIO name "GPIO<group>_<num>" ("GPIO" is case-insensitive,
 * both numbers decimal), e.g. "GPIO3_15" -> group 3, num 15. Trailing text
 * after the pin number is ignored. Does not check the ranges.
 * Returns 0, or -1 when the prefix or the '_' separator is missing.
 */
int XmComm_Gpio_getGroupAndNum(const char *name, int *group, int *num);

/*
 * Split str at the first occurrence of sep and parse both halves as
 * decimal (simple_strtoul semantics: parsing stops at the first non-digit,
 * no digits gives 0). str is not modified.
 * Returns 0, or -1 if str or sep is NULL or sep does not occur in str.
 */
int XmComm_String_separate2U32(const char *str, const char *sep,
			       u32 *first, u32 *second);

/*
 * Split str in place at the first occurrence of sep: the separator's first
 * character is overwritten with '\0', *first = str, *second = the text
 * after the separator. Returns 0, or -1 (str untouched) if str or sep is
 * NULL or sep does not occur.
 */
int XmComm_String_separate2Str(char *str, const char *sep,
			       char **first, char **second);

/*
 * Wildcard match of str against pattern: '*' matches any run of characters
 * (also empty), '?' exactly one character, everything else itself
 * (case-sensitive). Returns 1 on a match, 0 otherwise (also when either
 * pointer is NULL). See XmCommon/README.md for the corner cases in which
 * the vendor's matcher differed.
 */
int XmComm_String_isMatched(const char *str, const char *pattern);

/*
 * OR together the numbers in str separated by sep, e.g. "0x1|0x10|4" with
 * sep "|" -> 0x15. Each piece is hexadecimal if it starts with "0x"/"0X",
 * decimal otherwise. With sep == NULL the whole string is one number.
 * Modifies str in place (the separators are overwritten with '\0').
 * Returns the combined value (0 for an empty string).
 */
u32 XmComm_String_orU32(char *str, const char *sep);

#endif /* __KERNEL__ || HOST_TEST */

#ifdef __KERNEL__

/*
 * Busy-wait for us microseconds (the vendor looped udelay(1)). Atomic-safe;
 * the GPIO-I2C driver calls it with interrupts off.
 */
void XmComm_Time_delayUs(u32 us);

/* Wall-clock time (CLOCK_REALTIME) in milliseconds since the epoch. */
u64 XmComm_Time_getNowMs(void);

/*
 * printk a buffer as hex, 16 bytes per line, headed by
 * "at <tag>: size: <size>". size <= 0 prints only the header.
 */
void XmComm_Print_asHex(const char *tag, const void *buf, int size);

/* Transfer callback for XmComm_I2C_processReadWrite(): 0 or negative. */
typedef int (*xm_i2c_xfer_fn)(struct xm_i2c_rw *rw);

/*
 * Run an I2C ioctl on behalf of user space. arg points to a user-space
 * struct xm_i2c_rw whose msgs[] and msgs[i].data are user pointers. The
 * function copies the header, the messages and (for writes) the data into
 * kernel buffers, calls xfer() with a struct xm_i2c_rw that has the same
 * handle and count but kernel pointers, and for reads (is_read != 0)
 * copies each message's data back to the user buffers. All kernel copies
 * are freed before returning; xfer() must not keep pointers to them.
 *
 * Limits: 1..XM_I2C_MAX_MSGS messages, the lengths together at most
 * XM_I2C_MAX_LEN bytes; a message with len > 0 needs a data pointer.
 * Kernel buffers for reads start zeroed.
 * Returns 0, -EFAULT, -EINVAL, -ENOMEM, or xfer()'s negative result.
 * Process context only (copies from user space, allocates with GFP_KERNEL).
 */
int XmComm_I2C_processReadWrite(void __user *arg, xm_i2c_xfer_fn xfer,
				int is_read);

#define XM_I2C_MAX_MSGS	256
#define XM_I2C_MAX_LEN	(1024 * 1024)

#endif /* __KERNEL__ */

#endif /* XM_COMMON_H */
