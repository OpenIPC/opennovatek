/* SPDX-License-Identifier: GPL-2.0 */
/*
 * DEI (deinterlacer / temporal noise reduction) engine driver interface:
 * open_kdrv_dei.ko, in place of the vendor's kdrv_videoprocess/dei/kdrv_dei.ko
 * (v1.00.01). Its only user is open_kflow_dei.ko.
 *
 * The vendor exports three functions (dei_drv_eng_get_chip_num,
 * dei_drv_eng_get_eng_num, dei_drv_ctl_put_job) and passes its job
 * structures between kflow_dei and kdrv_dei only, so their layout is ours.
 * The fields and their grouping follow the vendor's job configuration (the
 * NA51068 SDK's dei321_drv.h struct dei321_config_s is the same block one
 * generation earlier: glb_ctl, gmm_param, tmnr_param, di_param, roi_param,
 * dma_param, boundary_param); what each field programs is in
 * docs/dei.md. Plain C types: the header also builds on the host.
 */
#ifndef _KDRV_VIDEOPROCESS_KDRV_DEI_H_
#define _KDRV_VIDEOPROCESS_KDRV_DEI_H_

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/list.h>
#define dei_list_head list_head
#else
struct dei_list_head {
	struct dei_list_head *next, *prev;
};
#endif

/* job (and head) status, written by the driver; the vendor's names */
enum dei_drv_sts {
	DEI_DRV_STS_IDLE = 0,
	DEI_DRV_STS_QUEUE,	/* queued, not in the engine yet */
	DEI_DRV_STS_PROC,	/* programmed into a link list */
	DEI_DRV_STS_PEND,	/* list fired, waiting for the engine */
	DEI_DRV_STS_DONE,	/* 4: finished */
	DEI_DRV_STS_FLUSH,	/* dropped by the driver */
	DEI_DRV_STS_ERROR,	/* 6: refused, bad parameters or engine error */
	DEI_DRV_STS_OK,		/* 7: dei_drv_ctl_put_job() accepted the head */
	DEI_DRV_STS_MAX
};

/* source format (register 0x008 [3:2]) */
enum dei_drv_src_fmt {
	DEI_DRV_SRC_YUV422_PRO = 0,	/* the two fields one after the other */
	DEI_DRV_SRC_YUV422_INTER,	/* interleaved fields (a frame) */
	DEI_DRV_SRC_MAX
};

/* destination format, as kflow passes it (converted to register codes) */
enum dei_drv_dst_fmt {
	DEI_DRV_DST_YUV422 = 0,		/* em TYPE_YUV422 (0x20) */
	DEI_DRV_DST_YUV422_SCE,		/* 0x21, compressed */
	DEI_DRV_DST_YUV420,		/* 0x10, semi-planar */
	DEI_DRV_DST_YUV420_SCE,		/* 0x11, compressed */
	DEI_DRV_DST_MAX
};

/* reference (previous frame) format (register 0x008 [5:4]) */
enum dei_drv_ref_fmt {
	DEI_DRV_REF_YUV422_PRO = 0,
	DEI_DRV_REF_YUV422_INTER,
	DEI_DRV_REF_MAX
};

/*
 * One picture: buffer size, the window inside it and its addresses.
 * addr[0]/[1]: source top/bottom field, destination channel 0/1 output,
 * reference top/bottom field. Physical addresses below 4 GiB. Source and
 * reference heights are the frame's (both fields; the engine takes h / 2
 * lines of each), destination heights the output frame's.
 */
struct dei_drv_img {
	unsigned int addr[2];
	unsigned char ddr_id[2];
	unsigned short reserved;
	unsigned int fmt;		/* enum dei_drv_src_fmt / dst_fmt / ref_fmt */
	unsigned short bg_w, bg_h;	/* buffer, pixels */
	unsigned short x, y;		/* window */
	unsigned short w, h;
};

struct dei_drv_gmm {			/* Gaussian-mixture motion model */
	unsigned char en;		/* 0x004 [6] */
	unsigned char scene_change_en;	/* 0x004 [7] */
	unsigned short scene_change_th;	/* 0x030 [15:0] */
	unsigned int buf_addr;		/* DMA 9: model buffer */
	unsigned int sc_w[2];		/* 0x034, 0x038 */
	unsigned int pre_sc_w[2];	/* 0x03C, 0x040 */
	unsigned int pmmb_sc_w[2];	/* 0x044, 0x048 */
	unsigned short alpha;		/* 0x04C [15:0] */
	unsigned short one_min_alpha;	/* 0x04C [30:16] */
	unsigned char init_val;		/* 0x050 [7:0] */
	unsigned char tb;		/* 0x050 [11:8] */
	unsigned char sigma;		/* 0x050 [16:12] */
	unsigned char tg;		/* 0x054 [31:28] */
	unsigned int alpha_accuracy;	/* 0x054 [27:0] */
	int prune;			/* 0x058 [17:0] */
};

struct dei_drv_tmnr {			/* temporal noise reduction */
	unsigned char en;		/* 0x004 [0] */
	unsigned char tmndi_en;		/* 0x004 [2] temporal deinterlace */
	unsigned char learn_en;		/* 0x004 [5] */
	unsigned char rlt_w;		/* 0x008 [0] */
	unsigned int var_addr;		/* DMA 6 */
	unsigned int motion_addr;	/* DMA 7 */
	unsigned char y_var, cb_var, cr_var, k;	/* 0x070 */
	unsigned char td_gmm_motion_en, auto_recover, rapid_recover;
	unsigned char trade_thres, suppress_strength, nf;	/* 0x074 */
	unsigned char var_offset, td_gmm_motion_th, motion_var;	/* 0x078 */
	unsigned char fcs_th, fcs_weight, fcs_en;		/* 0x078 [31:16] */
	unsigned short motion_th[9];	/* 0x07C..0x08C: top/nrm/bot x lft/nrm/rgt */
	unsigned char dpr_motion_th, dpr_cnt_th, dpr_mode, dpr_en;	/* 0x08C [31:16] */
};

struct dei_drv_di {			/* motion-adaptive deinterlace */
	unsigned char spdi_en;		/* 0x004 [1] spatial deinterlace */
	unsigned char pmmb_en;		/* 0x004 [8] */
	unsigned char colorkey_en;	/* 0x004 [9], 0x0A0 [7:0] */
	unsigned char fcs_en;		/* 0x004 [10] */
	unsigned int pmmb_addr;		/* DMA 8 */
	/* 0x0A4 */
	unsigned char top_motion_en, bot_motion_en, auto_th_en, strong_md_en;
	unsigned char mmb_en, smb_en, emb_en, lmb_en, corner_detect_en, gmm_motion_en;
	unsigned char all_motion, all_static;
	unsigned char strong_edge, strong_md_th, md_th;	/* 0x0A8 */
	unsigned char line_admit, lmb_th;			/* 0x0AC */
	unsigned char mmb_th, smb_th, emb_th;			/* 0x0B0 */
	unsigned char ela_h_th, ela_l_th;			/* 0x0B4 */
	unsigned char osg_top_en, osg_bot_en, mmb_scene_change_en;	/* 0x0B8 */
	unsigned short mmb_scene_change_th;
	unsigned char osg_ct, osg_nw, osg_cs;			/* 0x0BC */
	unsigned char osg_edge, osg_a, osg_logo_th;		/* 0x0C0 */
	unsigned char osg_nl, osg_nh;				/* 0x0C4 */
	unsigned char fcs_ymotion_en, fcs_cmp_rej_en, fcs_polar_judge_en;	/* 0x0C8 */
	unsigned char fcs_cmp_rej_th, fcs_rej_en;
	unsigned char boundary[4];	/* 0x190: ch0/ch1 row 1, ch0/ch1 last row */
};

/* one engine job: everything one link-list block programs */
struct dei_drv_job_cfg {
	struct dei_drv_img src;		/* DMA 0/1, 0x110..0x118 */
	struct dei_drv_img dst;		/* DMA 10/11, 0x134..0x13C */
	struct dei_drv_img ref_r;	/* DMA 2/3, 0x11C..0x124 */
	struct dei_drv_img ref_w;	/* DMA 4/5, 0x128..0x130 */
	unsigned char ch_en[2];		/* 0x004 [3], [4]: write dst.addr[0] / [1] */
	unsigned char reserved[2];
	struct dei_drv_gmm gmm;
	struct dei_drv_tmnr tmnr;
	struct dei_drv_di di;
};

struct dei_drv_job {
	struct dei_drv_job_cfg cfg;
	int status;			/* enum dei_drv_sts */
	struct dei_list_head list;	/* in head->job_list */
	void *priv;			/* the caller's */
};

/*
 * A group of jobs for one engine, completed together: callback(head) runs
 * once every job has a final status (DONE, ERROR or FLUSH), from the
 * driver's interrupt thread or, for a head refused at once, from
 * dei_drv_ctl_put_job() itself.
 */
struct dei_drv_job_head {
	unsigned int chip;
	unsigned int eng;		/* engine; sw_bal_mode=1 may move it */
	unsigned int reserved;
	unsigned short job_num;		/* entries in job_list */
	unsigned short reserved2;
	struct dei_list_head job_list;
	void (*callback)(struct dei_drv_job_head *head);
	void *priv;			/* the caller's */
	int status;			/* DONE if every job is, else ERROR */
	/* driver-private from here */
	struct dei_list_head node;
	unsigned int bscore;
	unsigned long ts_put, ts_fire, ts_done;
};

#define DEI_DRV_MAX_JOBS_PER_HEAD	8

#ifdef __KERNEL__
int dei_drv_eng_get_chip_num(void);
int dei_drv_eng_get_eng_num(void);
/* returns DEI_DRV_STS_OK, or DEI_DRV_STS_ERROR (the callback has run then, if any) */
int dei_drv_ctl_put_job(struct dei_drv_job_head *head);
#endif

#endif /* _KDRV_VIDEOPROCESS_KDRV_DEI_H_ */
