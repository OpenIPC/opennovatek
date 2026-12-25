/* SPDX-License-Identifier: GPL-2.0 */
/*
 * TVE100 (vendor kdrv_videoout/tve100/nvt_tve100.ko; open_nvt_tve100.ko):
 * the TV encoder and the video DACs (CVBS and VGA) at tve@f0840000.
 * What it exports to the LCD drivers (open_flcd300-common,
 * open_flcd200-common), and the /dev/tve100 ioctls.
 */
#ifndef _VIDEOOUT_TVE100_H_
#define _VIDEOOUT_TVE100_H_

#include <linux/ioctl.h>

/*
 * platform_video_dac_config(item, value): one DAC control field. The
 * numbering is the NA51103 build's (one more than the NA51068 SDK's
 * nvt_video_dac_config_t: item 2 is new). Power-down fields: 1 powers
 * the DAC (part) down, 0 up. Register offsets are in the TVE100 window.
 */
enum tve_dac_item {
	TVE_DAC_CVBS_PDA = 0,	/* 0x44 bit 0: CVBS DAC analog power down (dac_pdall) */
	TVE_DAC_CVBS_PDD,	/* 0x44 bit 1: CVBS DAC digital power down (dac_pd) */
	TVE_DAC_CVBS_B14,	/* 0x44 bit 14: cleared when the package has CVBS */
	TVE_DAC_VGA_PDA,	/* 0x58 bit 0: VGA DAC analog power down */
	TVE_DAC_VGA_PDD_R,	/* 0x5c bit 0: VGA R DAC power down */
	TVE_DAC_VGA_PDD_G,	/* 0x60 bit 0 */
	TVE_DAC_VGA_PDD_B,	/* 0x64 bit 0 */
	TVE_DAC_CVBS_TRIM,	/* 0x44 [11:4]: CVBS full-scale trim */
	TVE_DAC_VGA_TRIM_R,	/* 0x5c [11:4] */
	TVE_DAC_VGA_TRIM_G,	/* 0x60 [11:4] */
	TVE_DAC_VGA_TRIM_B,	/* 0x64 [11:4] */
	TVE_DAC_VGA_SRC,	/* 0x68 [1:0]: 0 LCD210, 1 LCD310_0, 2 LCD310_1 */
	TVE_DAC_CVBS_DET,	/* 0x40 [2:0]: plug detection op_en_sel, fw_op_en, hw_op_en */
	TVE_DAC_ITEMS
};

enum tve_vga_src {
	TVE_VGA_SRC_LCD210 = 0,
	TVE_VGA_SRC_LCD310_0,
	TVE_VGA_SRC_LCD310_1,
};

/* /dev/tve100: magic 't', all with a 4-byte struct tve_dev_ioct */
struct tve_dev_ioct {
	int data;
};

#define TV_DEV_IOC_MAGIC	't'
/* data 1: CVBS DAC on (analog and digital), 0: off */
#define TV_DEV_SET_EN		_IOWR(TV_DEV_IOC_MAGIC, 1, struct tve_dev_ioct)
/* data 1: VGA DACs on and the VGA_HS pin muxed, 0: off */
#define VGA_DEV_SET_EN		_IOWR(TV_DEV_IOC_MAGIC, 2, struct tve_dev_ioct)
/* data: the VGA DAC's source, enum tve_vga_src (NA51103 build) */
#define VGA_DEV_SET_SRC		_IOWR(TV_DEV_IOC_MAGIC, 3, struct tve_dev_ioct)

#ifdef __KERNEL__
/* 0, or -EINVAL (bad item) / -ENODEV (no TVE100 probed) */
int platform_video_dac_config(int item, int value);
/* 0x68 [1:0], the VGA DAC's source (TVE_DAC_VGA_SRC), or -ENODEV */
int platform_get_vga_src(void);
/*
 * platform_tve100_config(lcd_idx, res, mode): set the TV encoder up for
 * NTSC (res VOUT_RES_NTSC, 2) or PAL (VOUT_RES_PAL, 3) fed by an LCD210;
 * mode is the input control word, 2 or 6 as the vendor's. 0, or -EINVAL.
 */
int platform_tve100_config(int lcd_idx, int res, int mode);
#endif

#endif /* _VIDEOOUT_TVE100_H_ */
