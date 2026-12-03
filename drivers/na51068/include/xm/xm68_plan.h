/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What the NA51068 Xiongmai board drivers set up per chip: the I2C buses,
 * clocks and pads that the vendor's per-chip module builds hard-code.
 * No kernel dependencies (tests/xm68_plan_test.c builds it on the host).
 *
 *                      NT98321 (AHB80N04R-MH,   NT98323 (AHB80N16T-LM-V2,
 *                               AHB88N04R-LM)            NBD80N32RA-KL)
 *   video decoders     I2C 1, 2 decoders        I2C 0, 4 decoders
 *   decoder clocks     ext0_clk                 ext0_clk, ext1_clk
 *   external RTC       I2C 0                    I2C 1
 *   EEPROM             I2C 2                    I2C 2
 *
 * fvideo.ko is not loaded on the NBD board (no capture); its numbers there
 * are those of the NT98323 build.
 */
#ifndef XM68_PLAN_H
#define XM68_PLAN_H

#define XM68_EXTCLK0		0x1	/* ext0_clk, pad X_EXT0_CLK */
#define XM68_EXTCLK1		0x2	/* ext1_clk, pad X_EXT1_CLK */

#define XM68_VIDEO_RATE		27000000	/* decoder reference clock, from pll10 */
#define XM68_VIDEO_RESET_GPIO	106		/* GPIO_3(10): NVP61xx RSTB */
#define XM68_EEPROM_BUS		2
#define XM68_EEPROM_ADDR	0x50		/* 7-bit */

struct xm68_plan {
	int video_bus;		/* /dev/fvideodev commands 0 and 1 */
	int video_decoders;	/* decoders the vendor build expects (log only) */
	unsigned int extclk;	/* XM68_EXTCLK* */
	int rtc_bus;
};

/* chip: 98321, 98323, or anything else for "unknown" (NT98321's plan) */
static inline struct xm68_plan xm68_plan_for(int chip)
{
	struct xm68_plan p;

	if (chip == 98323) {
		p.video_bus = 0;
		p.video_decoders = 4;
		p.extclk = XM68_EXTCLK0 | XM68_EXTCLK1;
		p.rtc_bus = 1;
	} else {
		p.video_bus = 1;
		p.video_decoders = 2;
		p.extclk = XM68_EXTCLK0;
		p.rtc_bus = 0;
	}
	return p;
}

/* TOP EXTCLK pinmux bits for a clock mask (PIN_EXTCLK_CFG_CHn_1ST_PINMUX) */
static inline unsigned int xm68_extclk_pinmux(unsigned int extclk)
{
	return ((extclk & XM68_EXTCLK0) ? 0x01 : 0) |
	       ((extclk & XM68_EXTCLK1) ? 0x10 : 0);
}

#endif
