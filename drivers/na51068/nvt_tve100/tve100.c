// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103. NA51068's e-fuse has no CVBS ability bit: every
 * package has the output (the vendor's module does not ask either).
 */
#define TVE_CVBS_AVAILABLE()	1
/*
 * The CVBS DAC's full-scale trim when the e-fuse has none (an NT98321's
 * reads 0x271: [6:0] = 0x71, past 26..59): the block's own reset value,
 * 0xf0, which U-Boot's CVBS logo writes too. With NA51103's 0x20 an
 * AHB8008R-LME-NVT's composite out carried sync and no picture (black on
 * a decoder looped back to its BNC 1; 0x21 dim); 0x1f and 0x28..0xff
 * all give the picture.
 */
#define TVE_CVBS_TRIM_DEF	0xf0
/* the vendor's vdac_setting() powers the CVBS DAC for LCD210's TV output */
#define TVE_CVBS_DAC_ON_SETTING
#include "../../na51103/nvt_tve100/tve100.c"
