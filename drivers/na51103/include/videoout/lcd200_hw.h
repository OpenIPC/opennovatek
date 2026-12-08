/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Internal interfaces of the open LCD210 stack (not the vendor's; only
 * these three modules use them):
 *
 * - open_flcd200-drv: the controller (lcd2@f0820000): mode, planes,
 *   blending, colour management, the frame-done interrupt.
 * - open_flcd200-common: framebuffer devices over given memory (ffb200_*).
 */
#ifndef _VIDEOOUT_LCD200_HW_H_
#define _VIDEOOUT_LCD200_HW_H_

#include <linux/fb.h>
#include <linux/types.h>
#include <videoout/lcd200_logic.h>

/* ---- open_flcd200-drv ---- */

/* 0 once a controller is probed, else -ENODEV */
int lcd200_hw_present(void);
/*
 * Stop the controller, program the mode (an otype with a timing:
 * lcd200_timing_of()) and start it again with the planes as set. The
 * pixel clock is set from the timing. 0, -EINVAL, -ENODEV.
 */
int lcd200_hw_set_mode(int otype);
/* controller on/off without touching the mode (LCD200_IOC_SET_CHIPSTATE) */
void lcd200_hw_enable(int on);
/* the CVBS DAC's power (TVE100), as the vendor's platform_pmu_clock_gate() */
void lcd200_hw_cvbs_dac(int on);
int lcd200_hw_is_enabled(void);
int lcd200_hw_set_plane_addr(int plane, u32 paddr);
u32 lcd200_hw_get_plane_addr(int plane);
/* a VIM format; -EINVAL for one the controller does not have */
int lcd200_hw_set_plane_fmt(int plane, int vim);
/* 0: plane 0 only; 1: + sub picture 1 (plane 1); 2: + sub picture 2 (plane 2) */
void lcd200_hw_set_pip_mode(unsigned int mode);
void lcd200_hw_set_window(int plane, unsigned int x, unsigned int y, unsigned int w,
			  unsigned int h);
void lcd200_hw_set_blend(unsigned int high, unsigned int low);
void lcd200_hw_set_priority(int l0, int l1, int l2);
void lcd200_hw_set_ckey(int enable, unsigned int rgb888);
void lcd200_hw_set_palette(int index, unsigned int rgb565);
void lcd200_hw_set_iq(const lcd200_drv_iq_t *iq);
/*
 * The hardware cursor (32x32, 2 bits a pixel, 0 transparent, 1..3 colours
 * YCbCr), as the vendor's dev_cursor(): its place (rewritten at each
 * frame while it is on, as the vendor's interrupt does), colour k (1..3),
 * the image (lcd200_cursor_words()), on / off (FEATURE bit 12).
 */
void lcd200_hw_cursor_pos(int x, int y);
void lcd200_hw_cursor_color(int k, unsigned int ycbcr);
void lcd200_hw_cursor_image(const unsigned int words[64]);
void lcd200_hw_cursor_enable(int on);
/*
 * cb(data) runs in hard IRQ context at each frame done, and from a
 * timer standing in for it while the controller is off or its interrupt
 * does not come (no monitor clock, emulation): video jobs still finish.
 */
void lcd200_hw_set_vsync_cb(void (*cb)(void *data), void *data);
/* the frames per second the current mode runs at (0 when off) */
unsigned int lcd200_hw_fps(void);

/* ---- open_flcd200-pip ---- */

/*
 * LCD200_IOC_SET_WBADDR_EX for kernel users: plane 0 shows LCD310's
 * write-back ring (open_flcd300-pip's SET_WBADDR_EX with the same
 * buffers and shared memory). 0, -EINVAL, -ENOMEM.
 */
struct lcd200_wbaddr_ex;
int flcd200_set_wbaddr_ex(const struct lcd200_wbaddr_ex *wb);

/* ---- open_flcd200-common: framebuffers ---- */

struct ffb200;

struct ffb200_cfg {
	int lcd_idx;			/* 0 */
	int plane;			/* 0..2 */
	char id[16];			/* fix.id */
	unsigned int xres, yres;	/* visible */
	unsigned int buffers;		/* yres_virtual = yres * buffers */
	int vim;			/* LCD200_VIM_* */
	phys_addr_t paddr;		/* the memory; may change with ffb200_set_mem */
	void *vaddr;
	size_t size;
	/* the pip's handlers: fb ioctls, pan (new start address), mode change */
	int (*ioctl)(struct ffb200 *fb, unsigned int cmd, unsigned long arg);
	/* a 32-bit caller's (CONFIG_COMPAT; arg as the caller passed it), or NULL */
	int (*compat_ioctl)(struct ffb200 *fb, unsigned int cmd, unsigned long arg);
	int (*pan)(struct ffb200 *fb, u32 paddr);
	void *priv;
};

/* registers /dev/fbN; ERR_PTR on failure */
struct ffb200 *ffb200_create(const struct ffb200_cfg *cfg);
void ffb200_destroy(struct ffb200 *fb);
/*
 * the fb_info lock (the outer one, as the fb core takes it around an
 * ioctl), unless this task holds it already: false then; ffb200_set_mem()
 * and ffb200_set_vim() from the holder don't take it again
 */
bool ffb200_lock(struct ffb200 *fb);
void ffb200_unlock(struct ffb200 *fb, bool locked);
/* new memory and geometry, as from SET_MP_INIT; the device stays */
int ffb200_set_mem(struct ffb200 *fb, phys_addr_t paddr, void *vaddr, size_t size,
		   unsigned int xres, unsigned int yres, unsigned int buffers, int vim);
int ffb200_set_vim(struct ffb200 *fb, int vim);
const struct ffb200_cfg *ffb200_cfg(struct ffb200 *fb);
struct fb_info *ffb200_info(struct ffb200 *fb);
/* the address now shown (paddr + yoffset * line) */
u32 ffb200_scanout(struct ffb200 *fb);

#endif /* _VIDEOOUT_LCD200_HW_H_ */
