/* SPDX-License-Identifier: GPL-2.0 */
/*
 * OSG (on-screen graphics) engine driver interface: open_kdrv_osg.ko, in
 * place of the vendor's kdrv_videoosg/kdrv_osg.ko (v2.09.08).
 *
 * Ported from the NA51068 HDAL SDK's GPL header
 * k_driver/include/kdrv_videoosg/osg_drv_ctl.h (Novatek), with the
 * NA51103 build's layout: a job's target image and graphic source carry a
 * DDR id (dst_img.ddr_id, graph.img_ddr_id, graph.rot_ddr_id), which moves
 * every later field; struct osg_drv_job_cfg is 148 bytes (sts at 136, the
 * list link at 140) and struct osg_drv_job_head 28 bytes. The offsets are
 * pinned by static asserts in kdrv_osg/osg_main.c. Plain C: builds on the
 * host too (tests/kdrv_osg_test.c).
 */
#ifndef _KDRV_VIDEOOSG_OSG_DRV_CTL_H_
#define _KDRV_VIDEOOSG_OSG_DRV_CTL_H_

#include <kwrap/nvt_type.h>

/*
 * NA51068 builds this header with OSG_DRV_NO_DDR_ID (its own
 * include/kdrv_videoosg/osg_drv_ctl.h): the NA51068 SDK's layout has no
 * DDR ids, so struct osg_drv_job_cfg is 136 bytes there (sts at 124).
 * OSG_SET_DDR_ID() sets a DDR id where the layout has one.
 */
#ifdef OSG_DRV_NO_DDR_ID
#define OSG_DDR_ID(name)
#define OSG_SET_DDR_ID(lval, v)	((void)(v))
#else
#define OSG_DDR_ID(name)	UINT32 name;
#define OSG_SET_DDR_ID(lval, v)	((lval) = (v))
#endif

/*
 * NA51068 (OSG_MB_GRAPH_NEEDS_WORK 1): a graphic on a macroblock target
 * always takes the rotation pass, through the work buffer at rot_addr,
 * rotated or not; NA51103 only when rotated.
 */
#ifndef OSG_MB_GRAPH_NEEDS_WORK
#define OSG_MB_GRAPH_NEEDS_WORK	0
#endif

#ifdef __KERNEL__
#include <linux/list.h>
#define osg_list_head list_head
#else
struct osg_list_head {
	struct osg_list_head *next, *prev;
};
#endif

/* status of a job cfg (written by the driver) */
enum osg_drv_sts {
	OSG_DRV_STS_IDLE = 0,
	OSG_DRV_STS_QUEUE,	/* in a job list, not processed yet */
	OSG_DRV_STS_PROC,	/* in the engine */
	OSG_DRV_STS_PROC_END,
	OSG_DRV_STS_DONE,	/* 4: drawn */
	OSG_DRV_STS_FLUSH,	/* dropped by the driver */
	OSG_DRV_STS_ERROR,	/* 6: refused or engine error */
	OSG_DRV_STS_OK,		/* 7: osg_drv_ctl_put_job() accepted the head */
	OSG_DRV_STS_MAX
};

enum osg_drv_op_mode {
	OSG_DRV_GRAPH = 0,
	OSG_DRV_MASK,
	OSG_DRV_MOSAIC,
	OSG_DRV_OP_MAX
};

enum osg_drv_rotate_mode {
	OSG_DRV_ROT_0 = 0,
	OSG_DRV_ROT_270,
	OSG_DRV_ROT_90,
	OSG_DRV_ROT_MAX
};

/* target (background) picture formats */
enum osg_dst_img_fmt {
	OSG_DST_YUV422_PACK = 0,	/* raster */
	OSG_DST_YUV420_SEM_P,		/* raster, Y plane then UV */
	OSG_DST_YUV422_MB,		/* macroblock scan */
	OSG_DST_YUV420_MB,
	OSG_DST_YUV422_SCE,		/* compressed */
	OSG_DST_YUV420_SCE,
	OSG_DST_FMT_MAX
};

/* graphic (source) formats */
enum osg_src_img_fmt {
	OSG_SRC_ARGB1555 = 0,
	OSG_SRC_ARGB8888,
	OSG_SRC_1BIT_PALETTE,
	OSG_SRC_2BIT_PALETTE,
	OSG_SRC_4BIT_PALETTE,
	OSG_SRC_FMT_MAX
};

enum osg_mosaic_blk_size {
	OSG_MOSAIC_BLK_8X8 = 0,
	OSG_MOSAIC_BLK_16X16,
	OSG_MOSAIC_BLK_32X32,
	OSG_MOSAIC_BLK_64X64,
	OSG_MOSAIC_BLK_MAX,
};

/* alphas: 0..7 = 0, 12.5, ..., 75, 100 % (7 opaque) */
#define OSG_ALPHA_MAX	7

enum osg_hollow_bd_size {
	OSG_HOLLOW_BD_2PIX = 0,
	OSG_HOLLOW_BD_4PIX,
	OSG_HOLLOW_BD_6PIX,
	OSG_HOLLOW_BD_8PIX,
	OSG_HOLLOW_BD_MAX
};

struct osg_palette_info {	/* one register's byte order */
	UINT8 b;
	UINT8 g;
	UINT8 r;
	UINT8 a;
};

struct osg_drv_graph_cfg {		/* at cfg + 0x14 */
	UINT32 img_addr;		/* 0x14 graphic physical address */
	OSG_DDR_ID(img_ddr_id)		/* 0x18 */
	UINT16 disp_x;			/* 0x1c */
	UINT16 disp_y;			/* 0x1e */
	UINT16 img_w;			/* 0x20 */
	UINT16 img_h;			/* 0x22 */
	UINT32 src_fmt;			/* 0x24 enum osg_src_img_fmt */
	UINT32 rot_mode;		/* 0x28 enum osg_drv_rotate_mode */
	UINT32 rot_addr;		/* 0x2c rotation work buffer (rot_mode != 0) */
	UINT32 rot_size;		/* 0x30 */
	OSG_DDR_ID(rot_ddr_id)		/* 0x34 */
	UINT32 fg_alpha;		/* 0x38 0..7 */
	UINT32 bg_alpha;		/* 0x3c 0..7 */
	UINT8 color_key_en;		/* 0x40 */
	UINT8 color_key_ref_alpha;	/* 0x41 */
	struct osg_palette_info color_key;	/* 0x42 */
	struct osg_palette_info pal_tab[16];	/* 0x46 palette formats only */
};

struct osg_drv_mask_cfg {		/* at cfg + 0x14 */
	UINT16 disp_x;			/* 0x14 */
	UINT16 disp_y;			/* 0x16 */
	UINT16 img_w;			/* 0x18 */
	UINT16 img_h;			/* 0x1a */
	UINT8 hollow_en;		/* 0x1c */
	UINT32 hollow_bd_size;		/* 0x20 enum osg_hollow_bd_size */
	UINT8 y0;			/* 0x24 */
	UINT8 y1;			/* 0x25 */
	UINT8 cb;			/* 0x26 */
	UINT8 cr;			/* 0x27 */
	UINT32 fg_alpha;		/* 0x28 0..7 */
};

struct osg_drv_mosaic_cfg {		/* at cfg + 0x14 */
	UINT16 disp_x;			/* 0x14 */
	UINT16 disp_y;			/* 0x16 */
	UINT16 img_w;			/* 0x18 */
	UINT16 img_h;			/* 0x1a */
	UINT32 fg_alpha;		/* 0x1c 0..7 */
	UINT32 block_size;		/* 0x20 enum osg_mosaic_blk_size */
};

struct osg_drv_dst_img {		/* at cfg + 0x04 */
	UINT32 addr;			/* 0x04 physical address */
	OSG_DDR_ID(ddr_id)		/* 0x08 */
	UINT16 w;			/* 0x0c */
	UINT16 h;			/* 0x0e */
	UINT32 fmt;			/* 0x10 enum osg_dst_img_fmt */
};

/* one drawing operation; 148 bytes in this build */
struct osg_drv_job_cfg {
	UINT32 op;			/* 0x00 enum osg_drv_op_mode */
	struct osg_drv_dst_img dst_img;	/* 0x04 */
	union {				/* 0x14 */
		struct osg_drv_graph_cfg graph;
		struct osg_drv_mask_cfg mask;
		struct osg_drv_mosaic_cfg mosaic;
	};
	UINT32 sts;			/* 0x88 enum osg_drv_sts, set by the driver */
	struct osg_list_head list;	/* 0x8c in osg_drv_job_head.job_list_root */
};

/* a set of jobs completed together; 28 bytes */
struct osg_drv_job_head {
	UINT32 chip;			/* 0x00 */
	UINT32 eng;			/* 0x04 */
	UINT16 num;			/* 0x08 jobs in job_list_root */
	UINT32 id;			/* 0x0c caller's tag */
	struct osg_list_head job_list_root;	/* 0x10 of osg_drv_job_cfg.list */
	void (*callback)(struct osg_drv_job_head *head);	/* 0x18 all done */
};

/* ---- kdrv interface (handle based) ---- */

struct osg_drv_trig_sts {
	UINT32 ser_num;			/* trigger id */
	UINT32 sts;			/* 0 not queued, 1 queued */
};

/* engine count (OSG_KDRV_PARAM_HW_INFO, handle ignored) */
struct osg_drv_hw_info {
	UINT8 chip_num;
	UINT8 eng_num;
	UINT8 reserved;
};

typedef void (*osg_drv_cb)(UINT32 trig_id, UINT32 p0, UINT32 p1);

#define OSG_KDRV_PARAM_BASE 0x12340000
enum osg_kdrv_param_id {
	OSG_KDRV_PARAM_GEN_NODE = OSG_KDRV_PARAM_BASE,	/* set: add the current cfg */
	OSG_KDRV_PARAM_FLUSH_NODE,	/* set: drop the last added cfg */
	OSG_KDRV_PARAM_FLUSH_ALL_NODE,	/* set: drop all added cfgs */
	OSG_KDRV_PARAM_DST_IMG,		/* set/get struct osg_drv_dst_img */
	OSG_KDRV_PARAM_MOSAIC_CFG,	/* set/get struct osg_drv_mosaic_cfg */
	OSG_KDRV_PARAM_MASK_CFG,	/* set/get struct osg_drv_mask_cfg */
	OSG_KDRV_PARAM_GRAPH_CFG,	/* set/get struct osg_drv_graph_cfg */
	OSG_KDRV_PARAM_DONE_CB,		/* set/get osg_drv_cb */
	OSG_KDRV_PARAM_TRIG_STS,	/* get struct osg_drv_trig_sts */
	OSG_KDRV_PARAM_HW_INFO,		/* get struct osg_drv_hw_info (NA51103) */
	OSG_KDRV_PARAM_MAX
};
#define OSG_KDRV_PARAM_ID_MAX (OSG_KDRV_PARAM_MAX - OSG_KDRV_PARAM_BASE)

#ifdef __KERNEL__
/*
 * Queue a head of jobs (non-blocking, any context). Returns OSG_DRV_STS_OK
 * when accepted; head->callback(head) runs once every job has its sts set
 * (OSG_DRV_STS_DONE or OSG_DRV_STS_ERROR). OSG_DRV_STS_ERROR: refused,
 * no callback.
 */
enum osg_drv_sts osg_drv_ctl_put_job(struct osg_drv_job_head *head);

/* size of the rotation work buffer for a w x h graphic of src_fmt */
UINT32 osg_drv_uti_cal_rot_buf_size(UINT32 src_fmt, UINT32 w, UINT32 h);

/* handle = chip * engines + eng, or < 0 */
INT32 kdrv_osg_open(UINT32 chip, UINT32 eng);
INT32 kdrv_osg_close(UINT32 handle);
INT32 kdrv_osg_get(UINT32 handle, enum osg_kdrv_param_id param_id, void *p_param);
INT32 kdrv_osg_set(UINT32 handle, enum osg_kdrv_param_id param_id, void *p_param);
/* queue the cfgs added with GEN_NODE; returns the trigger id (>= 0) */
INT32 kdrv_osg_trigger(UINT32 handle, void *p_param);
#endif

#endif /* _KDRV_VIDEOOSG_OSG_DRV_CTL_H_ */
