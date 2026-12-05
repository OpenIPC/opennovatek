// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: utilities, log masks and hd_debug.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "hd_debug.h"
#include "hd_logger.h"
#include "hd_util.h"
#include "hdal_int.h"

/* Errors and warnings of every unit on by default, the rest off. */
unsigned int g_hd_mask_err = 0xffffffff;
unsigned int g_hd_mask_wrn = 0xffffffff;
unsigned int g_hd_mask_ind;
unsigned int g_hd_mask_msg = 0xffffffff;
unsigned int g_hd_mask_func;

void hd_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	fflush(stdout);
}

/* the kernel's microsecond clock (the time base of the media time stamps) */
UINT64 hd_gettime_us(VOID)
{
	struct timespec ts;
	UINT64 us = hd_common_ready() ? hd_chip_time_us() : 0;

	if (us)
		return us;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (UINT64)ts.tv_sec * 1000000u + (UINT64)ts.tv_nsec / 1000u;
}

UINT32 hd_gettime_ms(VOID)
{
	return (UINT32)(hd_gettime_us() / 1000u);
}

UINT32 hd_read_decimal_key_input(const CHAR *comment)
{
	char line[64];
	unsigned long v;

	if (comment)
		printf("%s: ", comment);
	fflush(stdout);
	if (!fgets(line, sizeof(line), stdin))
		return 0;
	v = strtoul(line, NULL, 10);
	return (UINT32)v;
}

static unsigned int *debug_mask(HD_DEBUG_PARAM_ID idx)
{
	switch (idx) {
	case HD_DEBUG_PARAM_ERR_MASK:	return &g_hd_mask_err;
	case HD_DEBUG_PARAM_WRN_MASK:	return &g_hd_mask_wrn;
	case HD_DEBUG_PARAM_IND_MASK:	return &g_hd_mask_ind;
	case HD_DEBUG_PARAM_MSG_MASK:	return &g_hd_mask_msg;
	case HD_DEBUG_PARAM_FUNC_MASK:	return &g_hd_mask_func;
	default:			return NULL;
	}
}

HD_RESULT hd_debug_init(void)
{
	return HD_OK;
}

HD_RESULT hd_debug_uninit(void)
{
	return HD_OK;
}

HD_RESULT hd_debug_get(HD_DEBUG_PARAM_ID idx, void *p_data)
{
	unsigned int *m = debug_mask(idx);

	if (!p_data)
		return HD_ERR_NULL_PTR;
	if (!m)
		return HD_ERR_PARAM;
	*(UINT32 *)p_data = *m;
	return HD_OK;
}

HD_RESULT hd_debug_set(HD_DEBUG_PARAM_ID idx, void *p_data)
{
	unsigned int *m = debug_mask(idx);

	if (!p_data)
		return HD_ERR_NULL_PTR;
	if (!m)
		return HD_ERR_PARAM;
	*m = *(UINT32 *)p_data;
	return HD_OK;
}

HD_RESULT hd_debug_run_menu(void)
{
	/* The vendor's interactive /proc-style menu is not provided. */
	return HD_ERR_NOT_SUPPORT;
}
