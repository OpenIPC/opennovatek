/* SPDX-License-Identifier: GPL-2.0 */
/*
 * LCD310: the interface between the open flcd300 modules (not a vendor
 * ABI: nothing outside them uses it).
 *
 * open_flcd300-common   output timings and formats (lcd310_logic.h), the
 *                       pixel clock, /proc/flcd300 and /proc/flcd300_1
 * open_flcd300-drv      the controllers (lcd3@f0800000, lcd3@f0810000):
 *                       registers, frame-end interrupt, the IQ files
 * open_flcd300-pip      what user space sees: /dev/fbN, /dev/hdal_lcd300_0,
 *                       the em display entity, the encoders (lcd_codec)
 */
#ifndef _VIDEOOUT_LCD310_H_
#define _VIDEOOUT_LCD310_H_

#include <videoout/lcd300.h>

#define LCD310_MAX_DEV	2

struct lcd310;
struct l3_plane;
struct l3_timing;
struct l3_wb;
struct proc_dir_entry;

/* open_flcd300-common */
struct proc_dir_entry *flcd300_proc_root(int idx);	/* /proc/flcd300, /proc/flcd300_1 */
int platform_chg_clk(int idx, int khz);		/* pixel clock: the rate set, kHz, or 0 */
int platform_get_clk(int idx);

/* open_flcd300-drv */
struct lcd310 *lcd310_get(int idx);		/* NULL if that controller is not there */
/*
 * Start the output at timing t with a desk_w x desk_h desktop (scaled to
 * the screen by the output scaler). Planes keep their configuration.
 */
int lcd310_set_mode(struct lcd310 *l, const struct l3_timing *t,
		    unsigned int desk_w, unsigned int desk_h);
void lcd310_stop(struct lcd310 *l);		/* timing generator off, planes off */
int lcd310_is_running(struct lcd310 *l);
/* the whole plane; taken at the next frame */
int lcd310_set_plane(struct lcd310 *l, int n, const struct l3_plane *p);
/* only the buffer address of an enabled plane; taken at the next frame */
int lcd310_flip(struct lcd310 *l, int n, unsigned int pa);
int lcd310_set_mixer(struct lcd310 *l, const int map[LCD300_PLANES]);
int lcd310_set_blend(struct lcd310 *l, const int blend[LCD300_PLANES]);
int lcd310_set_ckey(struct lcd310 *l, int plane, int enable, int r, int g, int b);
/* palette entry idx (0..255): RGB565, for the 1/2/4/8 bit formats */
int lcd310_set_palette(struct lcd310 *l, int idx, unsigned int rgb565);
/*
 * The write-back (struct l3_wb, lcd310_logic.h): kept, and applied while
 * the output runs (again after each mode); -EINVAL for one the controller
 * cannot do on the current desktop. lcd310_writeback_addr() moves an
 * enabled write-back to another buffer (the ring), taken at the next frame.
 */
int lcd310_set_writeback(struct lcd310 *l, const struct l3_wb *wb);
int lcd310_writeback_addr(struct lcd310 *l, unsigned int pa);
/*
 * The colour blocks of plane 0 or 1 (struct l3_iq, lcd310_logic.h): kept,
 * written while the output runs and again with each mode. -EINVAL for a
 * value out of range.
 */
struct l3_iq;
int lcd310_get_iq(struct lcd310 *l, int plane, struct l3_iq *q);
int lcd310_set_iq(struct lcd310 *l, int plane, const struct l3_iq *q);
/*
 * The hardware cursor: 64x64 at 4 bits a pixel over the screen, value k
 * (1..15) colour k - 1 (YCbCr), 0 transparent. pos: enable < 0 keeps it.
 */
int lcd310_cursor_pos(struct lcd310 *l, int enable, int x, int y);
int lcd310_cursor_enable(struct lcd310 *l, int enable);
int lcd310_cursor_colors(struct lcd310 *l, int first, int n, const unsigned int *ycbcr);
int lcd310_cursor_image(struct lcd310 *l, const unsigned int font[512]);
/* called from the IRQ thread after each frame end */
int lcd310_set_vsync_cb(struct lcd310 *l, void (*cb)(void *data), void *data);
unsigned int lcd310_frame_count(struct lcd310 *l);
/* the current output: screen size, desktop size, frames per second */
void lcd310_get_info(struct lcd310 *l, struct lcd300_sysinfo *info);

/*
 * open_flcd300-pip, for kernel users (the selftests): the write-back as
 * LCD300_IOC_SET_WRITEBACK and LCD300_IOC_SET_WBADDR_EX take it on
 * LCD310 #chip (0); 0 or a negative errno.
 */
int flcd300_set_writeback(int chip, const struct lcd300_write_back_xm *wb);
int flcd300_set_wbaddr_ex(int chip, const struct lcd300_wbaddr_ex *wb);
/* the frames written into the ring since SET_WBADDR_EX */
unsigned int flcd300_wb_frames(int chip);
/*
 * Any of the write-back ioctls of /dev/fbN (SET/GET_FHD_WB, SET_WRITEBACK,
 * SET/GET_WBADDR_EX, the XM jobs WB_52 / WB_53 / WB_56) with a kernel
 * pointer to its argument.
 */
int flcd300_wb_ioctl(int chip, unsigned int cmd, void *arg);

#endif /* _VIDEOOUT_LCD310_H_ */
