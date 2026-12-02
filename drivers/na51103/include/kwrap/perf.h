/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VOS performance marks. Ticks are microseconds of the SoC system timer
 * (timer 0, free running at 1 MHz); a 32-bit tick wraps after ~71.58 min.
 *
 * The list API records up to 32 (name, line, value, tick) marks:
 *
 *	vos_perf_list_reset();
 *	vos_perf_list_mark(__func__, __LINE__, 0);
 *	...
 *	vos_perf_list_dump();	(prints by index and by name)
 */
#ifndef _VOS_PERF_H_
#define _VOS_PERF_H_

#include <kwrap/nvt_type.h>

typedef UINT32 VOS_TICK;

void vos_perf_mark(VOS_TICK *p_tick);
VOS_TICK vos_perf_duration(VOS_TICK t_begin, VOS_TICK t_end);
void vos_perf_list_mark(const CHAR *p_name, UINT32 line_no, UINT32 cus_val);
void vos_perf_list_reset(void);
void vos_perf_list_dump(void);

#endif /* _VOS_PERF_H_ */
