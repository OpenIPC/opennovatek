/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The displays' line in /proc/flcd300_cmn/vg_info and
 * /proc/flcd200_cmn/vg_info, the vendor's "lcd summary information(new)":
 * open_vpd reads it on VPD_ENV_UPDATE into vpd_sys_info_t.lcd_info, as the
 * vendor's vpd (slvsys_init) does, and libhdal takes the display sizes
 * (clear window, syscaps, ...) from there. A display has a line once its
 * pip knows its mode (with suspend_state=1: after SET_MP_INIT).
 */
#ifndef _VIDEOOUT_VG_LCDINFO_H_
#define _VIDEOOUT_VG_LCDINFO_H_

#define VG_LCDINFO_NAME_LEN	48

struct vg_lcdinfo {
	int lcd_id;		/* the LCD's index within its kind */
	int type;		/* the em display entity type (TYPE_DISPLAY0 ...) */
	int chip;
	int fps;
	int fb0_w, fb0_h;	/* the video plane's window */
	int desk_id;		/* the desk resolution (the pip's indim) */
	char desk_name[VG_LCDINFO_NAME_LEN];
	int desk_w, desk_h;
	int out_id;		/* the output (the pip's otype) */
	char out_name[VG_LCDINFO_NAME_LEN];
	int out_w, out_h;
	unsigned long fb_addr;	/* the video plane's memory */
	int lcd_fmt;		/* LCD300_INFMT_* of the video plane */
	int max_pixel_per_bits;
};

/* 0 and the line filled, or <0: no line (the display has no mode) */
typedef int (*vg_lcdinfo_cb)(int idx, struct vg_lcdinfo *info);

#define VG_LCDINFO_MAX		3	/* lines per file, as the vendor's */

#define VG_LCDINFO_HEADER \
	"#lcd summary information(new): \n" \
	"#lcd_id, type, chip, framerate, fb0_win, desk info, output info, fb_addr, " \
	"lcd_fmt, max_pixel_per_bits \n"

/* the line; vpd reads it back with the braces taken out */
#define VG_LCDINFO_FMT "%d %d %d %d {%d %d} {%d %s %d %d} {%d %s %d %d} 0x%lx %d %d\n"
#define VG_LCDINFO_ARGS(i) (i)->lcd_id, (i)->type, (i)->chip, (i)->fps, \
	(i)->fb0_w, (i)->fb0_h, (i)->desk_id, (i)->desk_name, (i)->desk_w, (i)->desk_h, \
	(i)->out_id, (i)->out_name, (i)->out_w, (i)->out_h, (i)->fb_addr, (i)->lcd_fmt, \
	(i)->max_pixel_per_bits

/* open_flcd300-common, open_flcd200-common: cb NULL takes the line away */
int flcd300_register_lcdinfo(int idx, vg_lcdinfo_cb cb);
int flcd200_register_lcdinfo(int idx, vg_lcdinfo_cb cb);

#endif /* _VIDEOOUT_VG_LCDINFO_H_ */
