/* SPDX-License-Identifier: GPL-2.0 */
/* open_flcd300-pip: shared between its files */
#ifndef _FLCD300_PIP_H_
#define _FLCD300_PIP_H_

#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <videoout/lcd300.h>
#include <videoout/lcd310.h>
#include <videoout/lcd_codec.h>
#include <videoout/hdmi20.h>
#include "lcd310_logic.h"

struct fb_info;

#define PIP_WBJ_MAX	8		/* write-back jobs queued / finished, each */

struct pip_plane {
	int state;			/* user's on/off (LCD300_IOC_SET_PLANE_STATE) */
	int infmt;			/* LCD300_INFMT_* */
	unsigned long pa;		/* memory: from SET_MP_INIT, or our own */
	unsigned int len;
	void *va;			/* our own memory only */
	int own;
	unsigned int src_w, src_h;	/* picture size (the fb's resolution) */
	unsigned int dst_x, dst_y, dst_w, dst_h;	/* window on the desktop, 0: whole */
	unsigned int yoffset;		/* pan */
	struct lcd300_alpha_argb1555 alpha;
	struct lcd300_ckey ckey;
	struct fb_info *fb;
};

struct pip {
	struct mutex lock;
	struct lcd310 *lcd;
	int indim, otype;		/* current, -1 before the first mode */
	unsigned int dispdev;		/* HDMI_LCD300_RGB0 | VGA_LCD300_RGB0 ... */
	int vgadac;			/* user's VGA DAC state */
	struct pip_plane plane[LCD300_PLANES];
	int layer[LCD300_PLANES];
	int blend[LCD300_PLANES];
	/* the write-back (flcd300_wb.c) */
	struct l3_wb wb;		/* as applied */
	struct lcd300_fhd_wb fhd_wb;	/* the last SET_FHD_WB */
	struct lcd300_write_back_xm wb_xm;	/* the last SET_WRITEBACK */
	struct lcd300_wbaddr_ex wbx;	/* the ring (SET_WBADDR_EX) */
	u32 *wb_shm;			/* its shared memory */
	unsigned int wb_frames;
	/* XM's write-back jobs (WB_52 / WB_53): queued, being written, finished */
	spinlock_t wbj_lock;
	wait_queue_head_t wbj_wait;
	struct lcd300_wb_job wbj_q[PIP_WBJ_MAX], wbj_done[PIP_WBJ_MAX], wbj_cur;
	unsigned int wbj_qh, wbj_qn, wbj_dh, wbj_dn;
	int wbj_busy;			/* wbj_cur is being written */
	int wbj_owns;			/* the write-back is the jobs': p->wb_saved after */
	struct l3_wb wb_saved;
	unsigned int wbj_queued, wbj_finished, wbj_dropped;
	struct lcd300_mp mp;
	struct lcd300_scaleout scaleout;	/* the last SET_SCALEOUT (not applied) */
	int mp_init_done;
	/* the encoders */
	codec_setup_t hdmi_setup, vga_setup;
	videoout_dev_info_t hdmi_info, vga_info;
	int hdmi_on, vga_on;
	int vg_active;			/* plane 0 shows the em entity's frames */
};

extern struct pip pip0;
extern int suspend_state;

/* flcd300_pip.c */
int pip_set_mode(struct pip *p, int indim, int otype);
int pip_plane_apply(struct pip *p, int n);
void pip_stop(struct pip *p);
int pip_mp_init(struct pip *p, const struct lcd300_mp *mp);
void pip_mp_uninit(struct pip *p);
int pip_get_edid(struct pip *p, struct lcd300_edid *e);
int pip_get_device_capability(struct edid_info *info);

/* flcd300_fb.c */
int pip_fb_init(struct pip *p);
void pip_fb_exit(struct pip *p);
void pip_fb_update(struct pip *p, int n);	/* the fb's var/fix from the plane */
long pip_ioctl(struct pip *p, int plane, unsigned int cmd, unsigned long arg);
long pip_compat_ioctl(struct pip *p, int plane, unsigned int cmd, unsigned long arg);

/* flcd300_wb.c: the write-back */
int pip_wb_set(struct pip *p, const struct lcd300_write_back_xm *x);
int pip_wb_set_ring(struct pip *p, const struct lcd300_wbaddr_ex *x);
void pip_wb_vsync(struct pip *p);
void pip_wb_off(struct pip *p);
long pip_wb_ioctl(struct pip *p, unsigned int cmd, void *a);
void pip_wb_proc(struct pip *p, struct seq_file *m);
void pip_wb_init(struct pip *p);
int pip_wb_job_get(struct pip *p, struct lcd300_wb_job *j);

/* flcd300_vg.c: the em display entity */
int pip_vg_init(struct pip *p);
void pip_vg_exit(struct pip *p);
void pip_vg_vsync(void *data);
void pip_vg_proc(struct seq_file *m);

#endif
