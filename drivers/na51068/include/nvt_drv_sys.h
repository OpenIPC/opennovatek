/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103's <nvt_drv_sys.h> (open_nvt_drv_sys) on NA51068. There is no
 * nvt_drv_sys module on NA51068: nvt_jiffies (get_nvt_jiffies*) is in the
 * 4.9 kernel (plat-na51068/nvt_jiffies.c) with the same prototypes, and the
 * microsecond system counter (hwclock) is taken from the kernel's monotonic
 * clock. The timer block API (timer_open() ...) is not provided here.
 */
#ifndef _NA51068_NVT_DRV_SYS_H_
#define _NA51068_NVT_DRV_SYS_H_

#include_next <nvt_drv_sys.h>

#ifndef HOST_TEST
#include <linux/ktime.h>
#include <linux/math64.h>

static inline UINT64 na51068_hwclock_longcounter(void)
{
	return div_u64(ktime_get_ns(), 1000);
}
#define hwclock_get_longcounter()	na51068_hwclock_longcounter()
#define hwclock_get_counter()		((UINT32)na51068_hwclock_longcounter())
#define hwclock_diff_longcounter(a, b)	((b) - (a))
#define hwclock_is_longcounter_ready()	1
#endif

#endif /* _NA51068_NVT_DRV_SYS_H_ */
