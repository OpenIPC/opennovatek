/* SPDX-License-Identifier: GPL-2.0 */
/*
 * HDMI transmitter (vendor kdrv_videoout/hdmi/nvt_hdmi20.ko; open
 * open_nvt_hdmi20.ko): /dev/hdmi20's ioctls (the vendor's numbers) and
 * what it exports to the LCD drivers.
 */
#ifndef _VIDEOOUT_HDMI20_H_
#define _VIDEOOUT_HDMI20_H_

#ifdef __KERNEL__
#include <linux/ioctl.h>
#else
#include <sys/ioctl.h>
#endif
#include <videoout/lcd300.h>	/* struct edid_info */

#define HDMI_IOC_MAGIC		'i'
/* the monitor's modes and raw EDID (struct edid_info, 0x1408 bytes) */
#define HDMI_IOC_GET_EDID	_IOWR(HDMI_IOC_MAGIC, 1, struct edid_info)
/* the CEA short video descriptors (VICs) of the monitor, 32 bytes */
#define HDMI_IOC_GET_SVD	_IOWR(HDMI_IOC_MAGIC, 2, unsigned char[32])
/* the transmitter's video source, HDMI +0x500 [1:0]: 1 LCD310 #0, 2 LCD310 #1 */
#define HDMI_IOC_SET_SRC	_IOWR(HDMI_IOC_MAGIC, 3, int)

#ifdef __KERNEL__
/* the monitor's table (as HDMI_IOC_GET_EDID); 0, or -ENODEV with no monitor */
int nvt_hdmitx_get_edid_info(struct edid_info *info);
/* platform_hdmi_config(0, src) sets the source, (1, 0) reads it */
int platform_hdmi_config(int item, int value);
#endif

#endif /* _VIDEOOUT_HDMI20_H_ */
