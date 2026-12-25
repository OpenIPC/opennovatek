/* SPDX-License-Identifier: GPL-2.0 */
/* VOS delays and tick conversion. A tick is a kernel jiffy. */
#ifndef _VOS_UTIL_H_
#define _VOS_UTIL_H_

#include <kwrap/nvt_type.h>

#define VOS_UTIL_DELAY_INFINITELY	(-1)

/* -1 stays -1 (forever); other negative values give -1 too */
int vos_util_msec_to_tick(int msec);
void vos_util_delay_ms(int ms);		/* sleeps */
void vos_util_delay_us(int us);		/* sleeps */
void vos_util_delay_us_polling(int us);	/* busy-waits */

#endif /* _VOS_UTIL_H_ */
