/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The eFuse (OTP) queries the HDAL drivers make: trim values for the
 * analog outputs and "does this package have the block".
 *
 * On NA51103 the kernel's OTP driver provides efuse_readParamOps() and
 * efuse_check_available_extend2() only with CONFIG_NVT_OTP_SUPPORT, and
 * the SDK ships that driver's core as an AArch32 object alone, so the
 * AArch64 kernel has none. Without it every block counts as present and
 * no trim is read, so the drivers use their default trims, as the
 * kernel's own thermal, USB and SATA drivers do then. Other kernels
 * (NA51068) keep calling the functions directly.
 */
#ifndef _NVT_EFUSE_H_
#define _NVT_EFUSE_H_

#include <linux/errno.h>
#include <linux/kconfig.h>

/* callers declare the OTP functions (plat/efuse_protected.h or their own) */
#if defined(CONFIG_NVT_IVOT_PLAT_NA51103) && !IS_ENABLED(CONFIG_NVT_OTP_SUPPORT)
#define nvt_efuse_read_param(param, data)	((void)(param), (void)(data), -ENODEV)
#define nvt_efuse_available(ability)		((void)(ability), 1)
#else
#define nvt_efuse_read_param(param, data)	efuse_readParamOps(param, data)
#define nvt_efuse_available(ability) \
	efuse_check_available_extend2(ability, 0, NVT_EFUSE_VERSION)
#endif

#endif /* _NVT_EFUSE_H_ */
