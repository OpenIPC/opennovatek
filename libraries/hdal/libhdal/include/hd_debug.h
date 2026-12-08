/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Open HDAL: debug log masks and the interactive debug menu. */
#ifndef _HD_DEBUG_H_
#define _HD_DEBUG_H_

#include "hd_type.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Which of the five hd_logger.h masks hd_debug_get/set address (UINT32 data). */
typedef enum _HD_DEBUG_PARAM_ID {
	HD_DEBUG_PARAM_ERR_MASK,
	HD_DEBUG_PARAM_WRN_MASK,
	HD_DEBUG_PARAM_IND_MASK,
	HD_DEBUG_PARAM_MSG_MASK,
	HD_DEBUG_PARAM_FUNC_MASK,
	HD_DEBUG_PARAM_MAX,
	ENUM_DUMMY4WORD(HD_DEBUG_PARAM_ID)
} HD_DEBUG_PARAM_ID;

HD_RESULT hd_debug_init(void);
HD_RESULT hd_debug_get(HD_DEBUG_PARAM_ID idx, void *p_data);
HD_RESULT hd_debug_set(HD_DEBUG_PARAM_ID idx, void *p_data);
HD_RESULT hd_debug_uninit(void);
HD_RESULT hd_debug_run_menu(void);

#ifdef __cplusplus
}
#endif

#endif
