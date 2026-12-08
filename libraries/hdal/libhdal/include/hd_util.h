/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Open HDAL: small utilities (time stamps, console number input). */
#ifndef _HD_UTIL_H_
#define _HD_UTIL_H_

#include "hd_type.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Print comment, read a decimal number from stdin and return it. */
UINT32 hd_read_decimal_key_input(const CHAR *comment);
/* Monotonic time in milliseconds / microseconds (the HDAL clock). */
UINT32 hd_gettime_ms(VOID);
UINT64 hd_gettime_us(VOID);

#ifdef __cplusplus
}
#endif

#endif
