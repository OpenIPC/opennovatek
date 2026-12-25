/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User-space interface of /dev/fvideodev (open_XmVideo.ko), the same as
 * the vendor XmVideo.ko's: register access to the video chips (the AHD
 * decoders behind the capture ports) on the SoC's hardware I2C buses.
 *
 * The commands are plain numbers 0..6, not _IO() codes: that is what the
 * vendor module switches on and what its user space passes.
 */
#ifndef XM_VIDEO_H
#define XM_VIDEO_H

#include <linux/types.h>

#define XM_VIDEO_DEVICE		"/dev/fvideodev"

/*
 * One register access. Only the low byte of each field is used:
 * chip_addr is the 8-bit I2C address (the 7-bit one shifted left), reg an
 * 8-bit register number. The read commands set .data and copy the whole
 * structure back.
 */
struct fvideo_reg {
	__u32 chip_addr;
	__u32 reg;
	__u32 data;
};

/* FVIDEO_WRITE_TABLE's argument: 268 bytes the vendor copies in and ignores */
#define FVIDEO_TABLE_SIZE	268
struct fvideo_table {
	__u8 raw[FVIDEO_TABLE_SIZE];
};

#define FVIDEO_READ_REG		0	/* struct fvideo_reg, on bus g_I2C */
#define FVIDEO_WRITE_REG	1	/* struct fvideo_reg, on bus g_I2C */
#define FVIDEO_WRITE_TABLE	2	/* struct fvideo_table: accepted, no effect */
#define FVIDEO_READ_REG1	3	/* struct fvideo_reg, on bus g_I2C1 */
#define FVIDEO_WRITE_REG1	4	/* struct fvideo_reg, on bus g_I2C1 */
#define FVIDEO_SPREAD_REG	5	/* struct fvideo_reg: .data reads back 0 */
#define FVIDEO_SPWRITE_REG	6	/* struct fvideo_reg: accepted, no effect */

/* what a read returns in .data when the chip does not answer */
#define FVIDEO_READ_FAILED	0xff

#endif
