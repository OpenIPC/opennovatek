// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103. NA51068's e-fuse has no CVBS ability bit: every
 * package has the output (the vendor's module does not ask either).
 */
#define TVE_CVBS_AVAILABLE()	1
/* the vendor's vdac_setting() powers the CVBS DAC for LCD210's TV output */
#define TVE_CVBS_DAC_ON_SETTING
#include "../../na51103/nvt_tve100/tve100.c"
